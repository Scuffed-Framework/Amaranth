#pragma once
#include <atomic>
#include <cstddef>
#include <mimalloc.h>
#include <new>
#include <utility>

namespace SF::Engine
{
    struct RefCounts
    {
        std::atomic<int> strong{0};
        std::atomic<int> weak{1}; // collective weak ref held by all strong refs

        void (*DestroyObject)(RefCounts *) noexcept = nullptr;

        bool TryAddStrong() noexcept
        {
            int n = strong.load(std::memory_order_relaxed);
            while (n != 0)
                if (strong.compare_exchange_weak(n, n + 1, std::memory_order_acq_rel, std::memory_order_relaxed))
                    return true;
            return false;
        }

        int ReleaseWeak() noexcept
        {
            const int n = weak.fetch_sub(1, std::memory_order_acq_rel) - 1;
            if (n == 0)
                mi_free(this); // counts is at offset 0 of the block
            return n;
        }

        int ReleaseStrong() noexcept
        {
            const int n = strong.fetch_sub(1, std::memory_order_acq_rel) - 1;
            if (n == 0)
            {
                DestroyObject(this);
                ReleaseWeak(); // drop the collective weak ref
            }
            return n;
        }
    };

    class ReferenceCountedObject
    {
    public:
        explicit ReferenceCountedObject() : m_pCounts{nullptr} {}

        virtual ~ReferenceCountedObject() = default;

        RefCounts *GetReferenceCounts() const noexcept { return m_pCounts; }

        int AddReference() const { return m_pCounts->strong.fetch_add(1, std::memory_order_relaxed) + 1; }
        int Release() const { return m_pCounts->ReleaseStrong(); }

        int AddWeakReference() const noexcept { return m_pCounts->weak.fetch_add(1, std::memory_order_relaxed) + 1; }
        int ReleaseWeakReference() const noexcept { return m_pCounts->ReleaseWeak(); }

        int GetNumStrongReferences() const noexcept { return m_pCounts->strong.load(std::memory_order_relaxed); }
        int GetNumWeakReferences() const noexcept { return m_pCounts->weak.load(std::memory_order_relaxed); }

    private:
        RefCounts *m_pCounts;
    };

    template<typename T>
    class Ref
    {
    public:
        Ref() : reference(nullptr) {}

        Ref(T *in_reference) : reference(in_reference)
        {
            if (reference)
                reference->AddReference();
        }

        Ref(const Ref &copy) : reference(copy.reference)
        {
            if (reference)
                reference->AddReference();
        }

        template<typename CopyT>
        Ref(const Ref<CopyT> &copy)
        {
            reference = static_cast<T *>(copy.GetReference());
            if (reference)
                reference->AddReference();
        }

        Ref(Ref &&move) noexcept : reference(move.reference) { move.reference = nullptr; }

        template<typename CopyT>
        Ref(Ref<CopyT> &&move)
        {
            reference      = static_cast<T *>(move.GetReference());
            move.reference = nullptr;
        }

        ~Ref()
        {
            if (reference)
                reference->Release();
        }

        Ref &operator=(T *other)
        {
            if (reference != other)
            {
                if (other)
                    other->AddReference();
                if (reference)
                    reference->Release();

                reference = other;
            }
            return *this;
        }


        Ref &operator=(const Ref<T> &other) { return *this = other.reference; }

        template<typename OtherT>
        Ref &operator=(const Ref<OtherT> &other)
        {
            return *this = other.reference;
        }

        Ref &operator=(Ref &&other) noexcept
        {
            if (this != &other)
            {
                if (reference)
                    reference->Release();
                reference       = other.reference;
                other.reference = nullptr;
            }
            return *this;
        }

        template<typename OtherT>
        Ref &operator=(Ref<OtherT> &&other)
        {
            if (this != &other)
            {
                if (reference)
                    reference->Release();
                reference       = other.reference;
                other.reference = nullptr;
            }
            return *this;
        }

        operator bool() const { return reference != nullptr; }
        T *operator->() const { return reference; }
        operator T *() const { return reference; }
        T &operator*() const { return *reference; }

        T *GetReference() const { return reference; }

        bool operator==(const Ref<T> &other) const { return reference == other.reference; }
        bool operator==(T *other) const { return reference == other; }

    private:
        template<class OtherT>
        friend class Ref;
        T *reference;
    };
} // namespace SF::Engine
