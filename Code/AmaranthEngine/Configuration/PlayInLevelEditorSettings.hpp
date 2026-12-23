#pragma once

namespace Amaranth
{
    // for later :)
    enum PlayInEditorType : int
    {
        IN_EDITOR,
        NEW_FLOATING,
        NEW_PROC,
        SIMULATE
    };

    enum PlayNetMode : int
    {
        Standalone,
        Client,
        ListenServer
    };
    struct PlayInEditorResult
    {
        bool success;
        std::string error;

    public:
        static PlayInEditorResult Success() { return {true, ""}; }
        static PlayInEditorResult Failure(std::string error) { return {false, std::move(error)}; }
        [[nodiscard]] bool IsSuccess() const { return success; }

    private:
        PlayInEditorResult(bool success, std::string error) : success(success), error(std::move(error)) {}
    };
}