#pragma once

#include "cmdeck/commander/commander_ops_modals.hpp"
#include "cmdeck/commander/commander_vfs.hpp"
#include "cmdeck/commander/file_editor_modal.hpp"
#include "guikit/context.hpp"
#include "guikit/inspector.hpp"
#include "guikit/views/table.hpp"
#include "keel/array.h"
#include "keel/core.h"
#include "keel/function.h"
#include "keel/smart_ptr.h"
#include "keel/static_array.h"
#include "keel/string.h"

namespace cmdeck::commander {

/// Optional host-integration hooks when `CommanderWorkbench` is embedded inside a host (e.g. `cmdeck/shell`).
struct CommanderHostHooks {
    keel::Function<void(keel::StringRef msg, bool isError)> onStatus{};
    keel::Function<void()> onSaveUiConfig{};
    keel::Function<bool(keel::StringRef path)> canRunFile{};
    keel::Function<keel::StringRef(keel::StringRef path)> runActionLabel{};
    keel::Function<void(keel::StringRef path, keel::StringRef cwd)> onRunFile{};
    keel::Function<void(keel::StringRef path, keel::usize line1, keel::usize col1)> onOpenInIde{};
    keel::Function<void(keel::StringRef path, bool isDir, keel::StringRef cwd)> onPinShortcut{};
    keel::ArrayRef<guikit::inspector::InspectHostAction> inspectorHostActions{};
    keel::Function<void(const guikit::inspector::InspectActionContext& ctx)> onInspectorHostAction{};
};

struct CommanderWorkbenchConfig {
    bool asyncFileJobs = true;
    bool asyncInspectorWorker = true;
    bool showPinButton = false;
};

/// Cross-platform dual-pane file commander workbench (`cmdeck_commander` standalone app & `cmdeck/shell` Commander page).
/// Combines customizable dual-pane `Table` views, OS volume/mount switchers, `AddressBar` breadcrumbs + autocomplete,
/// `Ctrl+Q` Quick View, non-blocking async `Copy / Move / Delete` (`CommanderJobRunner`), `F4` `FileEditorModal`,
/// and direct `F3` / `Enter` `guikit::inspector::InspectorModal` (`MAT / HDF5 / Audio / Image / DICOM / CSV / XLS`).
class CommanderWorkbench {
public:
    explicit CommanderWorkbench(
        ICommanderVfs* customVfs = nullptr,
        const CommanderWorkbenchConfig& cfg = {}
    );
    ~CommanderWorkbench() noexcept = default;

    CommanderWorkbench(const CommanderWorkbench&) = delete;
    CommanderWorkbench& operator=(const CommanderWorkbench&) = delete;

    [[nodiscard]] ICommanderVfs& Vfs() noexcept { return *m_vfs; }
    void SetVfs(ICommanderVfs* customVfs);

    void SetPanePath(keel::usize paneIdx, keel::StringRef path, keel::StringRef selectEntry = {});
    [[nodiscard]] keel::StringRef PanePath(keel::usize paneIdx) const noexcept;
    void ReloadPane(keel::usize paneIdx, keel::StringRef selectEntry = {});
    void ReloadAllPanes();
    void RefreshVolumes();

    void SetQuickView(bool enabled);
    [[nodiscard]] bool IsQuickView() const noexcept { return m_quickView; }
    [[nodiscard]] keel::usize ActivePaneIndex() const noexcept { return m_activePane; }

    // Multi-file tagging & selection (`Insert`, `Space`, `*`, `+` mask, `Ctrl+Click` / `Shift+Click` / `Ctrl+A`)
    void ToggleMarkEntry(keel::usize paneIdx, keel::StringRef entryName);
    keel::usize SelectByMask(keel::usize paneIdx, keel::StringRef maskPattern, bool selectMatches = true);
    void InvertSelection(keel::usize paneIdx);
    void ClearSelection(keel::usize paneIdx);
    [[nodiscard]] bool IsEntryMarked(keel::usize paneIdx, keel::StringRef entryName) const noexcept;
    [[nodiscard]] keel::usize MarkedCount(keel::usize paneIdx) const noexcept;
    [[nodiscard]] keel::u64 MarkedBytes(keel::usize paneIdx) const noexcept;
    void CollectEffectiveBatchItems(keel::usize paneIdx, keel::Array<CommanderBatchItem>& out) const;

    [[nodiscard]] bool OpenViewer(
        keel::StringRef path,
        const keel::Function<void(keel::StringRef msg, bool isError)>& onStatus = {}
    );
    [[nodiscard]] bool OpenEditor(
        keel::StringRef path,
        bool allowCreateNew = false,
        const keel::Function<void(keel::StringRef msg, bool isError)>& onStatus = {}
    );
    void OpenInspector(keel::StringRef path);
    void NavigateEditorTo(keel::usize line1, keel::usize col1);
    void CloseAllModals() noexcept;

    [[nodiscard]] CommanderMode ActiveMode() const noexcept;
    [[nodiscard]] bool IsAnyModalOpen() const noexcept;
    [[nodiscard]] guikit::inspector::InspectorModal& InspectorModal() noexcept { return m_inspectorModal; }
    [[nodiscard]] guikit::inspector::FileInspectSource& InspectSource() noexcept { return m_inspectSource; }
    [[nodiscard]] CommanderOpsModals& OpsModals() noexcept { return m_opsModals; }

    void ApplyConfigLine(keel::StringRef line);
    void AppendConfig(keel::String& outCfg) const;

    void Render(
        guikit::Context& ui,
        bool externalModalOpen = false,
        const CommanderHostHooks& hooks = {}
    );

    /// Optional separate overlay pass when a host renders editor/inspector modals at a higher layer.
    void RenderOverlayModals(
        guikit::Context& ui,
        bool externalModalOnTop = false,
        const CommanderHostHooks& hooks = {}
    );

    void SetDeferOverlayModals(bool defer) noexcept { m_deferOverlayModals = defer; }

private:
    struct Pane {
        keel::String path{};
        keel::String pathInput{};
        keel::Array<keel::String> history{};
        keel::Array<CommanderDirEntry> rawEntries{};
        keel::Array<CommanderDirEntry> entries{};
        keel::Array<keel::String> markedNames{};
        guikit::TableViewState tableState{};
        bool showDateModified = false;
        bool showType = true;
        bool showSize = true;
        bool showHiddenFiles = true;
        CommanderSortKey sortKey = CommanderSortKey::Name;
        bool sortAsc = true;
        keel::u32 tableResetRev = 0u;
        bool needsReload = true;
        bool isEditingAddress = false;
        keel::String errorMsg{};
        keel::usize dirCount = 0u;
        keel::usize fileCount = 0u;
        keel::u64 totalFileBytes = 0u;
    };

    void BindInspectorVirtualReaderIfNeeded();
    void RecordPaneHistory(keel::usize paneIdx, keel::StringRef path);
    void RebuildPaneView(keel::usize paneIdx, keel::StringRef selectEntry = {});
    void NavigateUp(keel::usize paneIdx);
    void SwapPanes();
    [[nodiscard]] bool HasParentRow(keel::usize paneIdx) const noexcept;
    [[nodiscard]] bool IsParentRowSelected(keel::usize paneIdx) const noexcept;
    [[nodiscard]] const CommanderDirEntry* SelectedEntry(keel::usize paneIdx) const noexcept;
    [[nodiscard]] bool IsInspectableFile(keel::StringRef path) const noexcept;
    void UpdateQuickView();

    void ActivateRow(keel::usize paneIdx, keel::usize tableRowIdx, const CommanderHostHooks& hooks);
    void TriggerRunSelected(const CommanderHostHooks& hooks);
    void TriggerView(const CommanderHostHooks& hooks);
    void TriggerEdit(const CommanderHostHooks& hooks);
    void TriggerCopy(const CommanderHostHooks& hooks);
    void TriggerRenMov(const CommanderHostHooks& hooks);
    void TriggerMkdir();
    void TriggerNewFile();
    void TriggerDelete(const CommanderHostHooks& hooks);
    void TriggerPin(const CommanderHostHooks& hooks);

    void HandleShortcuts(guikit::Context& ui, bool externalModalOpen, const CommanderHostHooks& hooks);
    void RenderPanels(guikit::Context& ui, const CommanderHostHooks& hooks);

    CommanderWorkbenchConfig m_cfg{};
    NativeCommanderVfs m_nativeVfs{};
    ICommanderVfs* m_vfs = nullptr;
    keel::Array<CommanderVolume> m_volumes{};

    keel::StaticArray<Pane, 2> m_panes{};
    keel::usize m_activePane = 0u;
    keel::f32 m_splitRatio = 0.50f;
    bool m_quickView = false;
    keel::String m_quickViewPath{};
    keel::String m_quickViewText{};
    bool m_deferOverlayModals = false;

    CommanderOpsModals m_opsModals;
    FileEditorModal m_editorModal{};
    guikit::inspector::FileInspectSource m_inspectSource;
    guikit::inspector::InspectorModal m_inspectorModal{};
};

} // namespace cmdeck::commander
