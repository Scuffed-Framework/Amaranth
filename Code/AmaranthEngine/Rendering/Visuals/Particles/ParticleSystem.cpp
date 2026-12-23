#include "ParticleSystem.hpp"

#include <Engine/Log/Log.hpp>
#include <Rendering/RHI/Descriptors/BindGroupBuilder.hpp>
#include <Rendering/RenderSystem.hpp>

#include <numeric>
#include <stdexcept>

namespace Amaranth
{
    ParticleSystem::ParticleSystem()
    {
        // Populate the free-handle pool in reverse so handle 0 is handed out first.
        freeHandles_.resize(MAX_EMITTERS);
        std::iota(freeHandles_.rbegin(), freeHandles_.rend(), 0u);

        // Initialize all emitter slots as inactive.
        for (auto &e: emitters_)
            e.active = false;
    }

    bool ParticleSystem::Initialize()
    {
        // Runs after RenderSystem::PostInit(), so the shared samplers exist. The constructor runs before that.
        CreateBuffers();
        CreatePipeline();
        CreateDescriptorSet();
        WriteDescriptors();

        Log::Info("[ParticleSystem] Initialised. Budget: {} particles, {} emitters.", MAX_TOTAL_PARTICLES,
                  MAX_EMITTERS);
        return InitSuccess;
    }

    void ParticleSystem::Update()
    {
        if (activeEmitterCount_ == 0)
            return;

        static auto lastTime = std::chrono::steady_clock::now();
        const auto now       = std::chrono::steady_clock::now();
        const float dt       = std::chrono::duration<float>(now - lastTime).count();
        lastTime             = now;

        elapsedTime_ += dt;

        for (auto &e: emitters_)
        {
            if (!e.active)
                continue;
            e.accumulator += e.params.emissionRate * dt;
        }

        UploadEmitterParams();
        DispatchSimulation(dt);
    }

    ParticleSystem::EmitterHandle ParticleSystem::AddEmitter(const EmitterParams &params)
    {
        if (freeHandles_.empty())
        {
            Log::Warning("[ParticleSystem] Emitter capacity ({}) reached.", MAX_EMITTERS);
            return INVALID_EMITTER;
        }

        const EmitterHandle h = freeHandles_.back();
        freeHandles_.pop_back();

        emitters_[h].params              = params;
        emitters_[h].params.emitterIndex = h;
        // Assign each emitter an equal slice of the global particle pool.
        emitters_[h].params.maxParticles = MAX_TOTAL_PARTICLES / MAX_EMITTERS;
        emitters_[h].active              = true;
        emitters_[h].accumulator         = 0.0f;

        ++activeEmitterCount_;
        return h;
    }

    void ParticleSystem::RemoveEmitter(EmitterHandle handle)
    {
        if (handle >= MAX_EMITTERS || !emitters_[handle].active)
            return;

        emitters_[handle].active = false;
        freeHandles_.push_back(handle);
        --activeEmitterCount_;
    }

    ParticleEmitter &ParticleSystem::GetEmitter(EmitterHandle handle)
    {
        if (handle >= MAX_EMITTERS)
            throw std::out_of_range("[ParticleSystem] Invalid emitter handle.");
        return emitters_[handle];
    }

    void ParticleSystem::CreateBuffers()
    {
        particleBuffer_ = std::make_unique<Buffer>(sizeof(GpuParticle) * MAX_TOTAL_PARTICLES,
                                                   RHI::BufferUsageFlags::Storage | RHI::BufferUsageFlags::Vertex);

        emitterBuffer_ = std::make_unique<Buffer>(sizeof(EmitterParams) * MAX_EMITTERS, RHI::BufferUsageFlags::Storage);

        freelistBuffer_ = std::make_unique<Buffer>(
                sizeof(uint32_t), RHI::BufferUsageFlags::Storage | RHI::BufferUsageFlags::TransferDst,
                RHI::MemoryUsage::DeviceLocal, std::as_bytes(std::span{&MAX_TOTAL_PARTICLES, 1}));

        Log::Info("[ParticleSystem] Buffers created. Particle SSBO: {} MiB",
                  (sizeof(GpuParticle) * MAX_TOTAL_PARTICLES) / (1024 * 1024));
    }

    void ParticleSystem::CreatePipeline()
    {
        computePipeline_ = std::make_unique<ComputePipeline>("Shaders/Particles/Particle.shader"_asset);
    }

    void ParticleSystem::CreateDescriptorSet() { descriptorSet_ = std::make_unique<BindGroup>(*computePipeline_); }

    void ParticleSystem::WriteDescriptors()
    {
        BindGroupWriteBuilder(*descriptorSet_, *computePipeline_)
                .Buffer(0, particleBuffer_->GetBuffer(), RHI::DescriptorType::StorageBuffer, 0)
                .Buffer(1, emitterBuffer_->GetBuffer(), RHI::DescriptorType::StorageBuffer, 0)
                .Buffer(2, freelistBuffer_->GetBuffer(), RHI::DescriptorType::StorageBuffer, 0)
                .Build()
                .Apply();
    }

    void ParticleSystem::UploadEmitterParams() const
    {
        auto *dst = static_cast<EmitterParams *>(static_cast<void *>(emitterBuffer_->GetMappedPointer()));

        for (uint32_t i = 0; i < MAX_EMITTERS; ++i)
        {
            if (emitters_[i].active)
                dst[i] = emitters_[i].params;
            else
                dst[i].emissionRate = 0.0f; // shader skips emitters with zero rate
        }
    }

    void ParticleSystem::DispatchSimulation(float dt)
    {
        RHI::CommandList *cmd = RenderSystem::Get()->GetLogicalDevice()->AcquireCommandList().value();

        Buffer::Barrier(*cmd, *particleBuffer_, RHI::ResourceState::ShaderResource, RHI::ResourceState::ShaderResource,
                        0, particleBuffer_->GetSize());

        cmd->BindComputePipeline(computePipeline_->GetPipeline());

        descriptorSet_->Bind(*cmd);

        ParticlePushConstants pc{};
        pc.deltaTime    = dt;
        pc.time         = elapsedTime_;
        pc.emitterCount = activeEmitterCount_;

        cmd->PushConstants(RHI::ShaderStage::Compute, 0, std::as_bytes(std::span(&pc, 1)));

        constexpr uint32_t LOCAL_SIZE = 256;
        cmd->Dispatch((MAX_TOTAL_PARTICLES + LOCAL_SIZE - 1) / LOCAL_SIZE, 1, 1);

        Buffer::Barrier(*cmd, *particleBuffer_, RHI::ResourceState::ShaderResource, RHI::ResourceState::ShaderResource,
                        0, particleBuffer_->GetSize());
    }

} // namespace Amaranth
