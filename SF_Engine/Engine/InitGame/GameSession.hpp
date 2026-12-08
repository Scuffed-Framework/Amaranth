#pragma once
#include <Core/UUID.hpp>
#include <Device/MicrophoneController.hpp>
#include <cstdint>
#include <string>

namespace SF::Engine
{
    struct GameSession
    {
        std::uint32_t maxSpectators;
        std::uint32_t maxPlayers;
        std::uint32_t maxPartySize;
        std::uint32_t maxSplitscreenPlayers = 4;

        MicrophoneRecordMode micMode = MicrophoneRecordMode::PushToTalk;
        std::wstring sessionName;

        UUID GetNextPlayerID();

        virtual bool ProcessAutoLogin();
        virtual void OnLoginComplete(const UUID &playerID, bool success, const std::string &error);
        virtual std::string ApproveLogin(const std::string options);

        virtual void RegisterPlayer(const UUID &playerID, bool fromInvitation);
    };
} // namespace SF::Engine
