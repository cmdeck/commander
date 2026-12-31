#pragma once

#include "cmdeck/commander/commander_vfs.hpp"
#include "guikit/context.hpp"
#include "guikit/fields/text_area.hpp"
#include "keel/core.h"
#include "keel/function.h"
#include "keel/string.h"

namespace cmdeck::commander {

struct FileEditorModalCallbacks {
    keel::Function<void(keel::StringRef msg, bool isError)> onStatus{};
    keel::Function<void(keel::StringRef savedDir, keel::StringRef savedName)> onFileSaved{};
    keel::Function<bool(keel::StringRef path)> canRunFile{};
    keel::Function<void(keel::StringRef path)> onRunFile{};
    keel::Function<void(keel::StringRef path, keel::usize line1, keel::usize col1)> onOpenInIde{};
};

/// Modal text/code editor (`F4`) and text/hex viewer (`F3`) with binary & large-file guard (`kMaxEditableFileBytes`).
class FileEditorModal {
public:
    [[nodiscard]] bool OpenViewer(
        ICommanderVfs& vfs,
        keel::StringRef path,
        const keel::Function<void(keel::StringRef msg, bool isError)>& onStatus = {}
    );
    [[nodiscard]] bool OpenEditor(
        ICommanderVfs& vfs,
        keel::StringRef path,
        bool allowCreateNew = false,
        const keel::Function<void(keel::StringRef msg, bool isError)>& onStatus = {}
    );

    void NavigateTo(keel::usize line1, keel::usize col1);
    void Close() noexcept;

    [[nodiscard]] bool IsOpen() const noexcept { return m_open; }
    [[nodiscard]] bool IsDiscardPromptOpen() const noexcept { return m_discardModalOpen; }
    [[nodiscard]] bool IsFullscreen() const noexcept { return m_fullscreen; }
    void SetFullscreen(bool fs) noexcept { m_fullscreen = fs; }
    [[nodiscard]] CommanderMode Mode() const noexcept {
        if (!m_open) return CommanderMode::Panels;
        return m_isEditor ? CommanderMode::Editor : CommanderMode::Viewer;
    }
    [[nodiscard]] keel::StringRef Path() const noexcept { return m_path.as_ref(); }
    [[nodiscard]] bool IsDirty() const noexcept { return m_isEditor && m_dirty; }

    void Render(
        guikit::Context& ui,
        ICommanderVfs& vfs,
        bool externalModalOnTop,
        const FileEditorModalCallbacks& cbs
    );

private:
    [[nodiscard]] bool Save(ICommanderVfs& vfs, const FileEditorModalCallbacks& cbs);
    void RequestClose() noexcept;

    bool m_open = false;
    bool m_isEditor = false;
    bool m_fullscreen = false;
    keel::String m_path{};
    keel::String m_text{};
    bool m_isBinary = false;
    bool m_viewerWordWrap = false;
    bool m_dirty = false;
    bool m_discardModalOpen = false;
    guikit::TextAreaController m_viewerCtrl{};
    guikit::TextAreaController m_editorCtrl{};
};

} // namespace cmdeck::commander
