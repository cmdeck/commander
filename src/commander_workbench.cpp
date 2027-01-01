#include "cmdeck/commander/commander_workbench.hpp"

#include "guikit/core.hpp"
#include "keel/format.h"
#include "keel/fs.h"

namespace cmdeck::commander {

namespace {

constexpr char AsciiLowerCmd(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? keel::as<char>(c - 'A' + 'a') : c;
}

bool WildcardMatchSingleIcase(keel::StringRef pat, keel::StringRef str) noexcept {
    keel::usize p = 0u;
    keel::usize s = 0u;
    keel::usize starP = keel::kInvalidIndex;
    keel::usize starS = 0u;
    while (s < str.size()) {
        if (p < pat.size() && (pat[p] == '?' || AsciiLowerCmd(pat[p]) == AsciiLowerCmd(str[s]))) {
            ++p;
            ++s;
        } else if (p < pat.size() && pat[p] == '*') {
            starP = p++;
            starS = s;
        } else if (starP != keel::kInvalidIndex) {
            p = starP + 1u;
            s = ++starS;
        } else {
            return false;
        }
    }
    while (p < pat.size() && pat[p] == '*') {
        ++p;
    }
    return p == pat.size();
}

bool WildcardMatchMultiMaskIcase(keel::StringRef maskList, keel::StringRef name) noexcept {
    keel::StringRef rem = maskList.trim();
    if (rem.empty() || rem == "*.*") {
        return true;
    }
    while (!rem.empty()) {
        const keel::usize sc = rem.find(';');
        const keel::StringRef tok = ((sc == keel::kInvalidIndex) ? rem : rem.substr(0u, sc)).trim();
        rem = (sc == keel::kInvalidIndex) ? keel::StringRef{} : rem.substr(sc + 1u);
        if (tok.empty()) continue;
        if (tok == "*.*" || WildcardMatchSingleIcase(tok, name)) {
            return true;
        }
    }
    return false;
}

} // namespace

CommanderWorkbench::CommanderWorkbench(
    ICommanderVfs* customVfs,
    const CommanderWorkbenchConfig& cfg
)
    : m_cfg(cfg)
    , m_vfs(customVfs ? customVfs : &m_nativeVfs)
    , m_opsModals(cfg.asyncFileJobs)
    , m_inspectSource(cfg.asyncInspectorWorker) {
    BindInspectorVirtualReaderIfNeeded();
    RefreshVolumes();
    const keel::String leftInit = m_vfs->DefaultLeftPath();
    const keel::String rightInit = m_vfs->DefaultRightPath();
    SetPanePath(0u, leftInit.as_ref());
    SetPanePath(1u, rightInit.as_ref());
}

void CommanderWorkbench::SetVfs(ICommanderVfs* customVfs) {
    m_vfs = customVfs ? customVfs : &m_nativeVfs;
    m_inspectSource.InvalidateAll();
    BindInspectorVirtualReaderIfNeeded();
    RefreshVolumes();
    SetPanePath(0u, m_vfs->DefaultLeftPath().as_ref());
    SetPanePath(1u, m_vfs->DefaultRightPath().as_ref());
}

void CommanderWorkbench::BindInspectorVirtualReaderIfNeeded() {
    if (m_vfs && m_vfs->NeedsVirtualInspectReader()) {
        ICommanderVfs* vfsPtr = m_vfs;
        m_inspectSource.SetVirtualFileReader([vfsPtr](keel::StringRef path) {
            return vfsPtr->ReadAllBytes(path);
        });
    } else {
        m_inspectSource.SetVirtualFileReader({});
    }
}

void CommanderWorkbench::RefreshVolumes() {
    if (m_vfs) {
        m_vfs->ListVolumes(m_volumes);
    }
}

keel::StringRef CommanderWorkbench::PanePath(keel::usize paneIdx) const noexcept {
    if (paneIdx >= 2u) {
        return {};
    }
    return m_panes[paneIdx].path.as_ref();
}

void CommanderWorkbench::RecordPaneHistory(keel::usize paneIdx, keel::StringRef path) {
    if (paneIdx >= 2u || path.empty()) {
        return;
    }
    auto& hist = m_panes[paneIdx].history;
    for (keel::usize i = 0u; i < hist.size(); ++i) {
        if (hist[i].as_ref() == path) {
            hist.erase(i);
            break;
        }
    }
    keel::Array<keel::String> next{};
    next.reserve(hist.size() + 1u);
    next.push_back(keel::String::from(path));
    for (keel::usize i = 0u; i < hist.size() && next.size() < kMaxPaneHistoryEntries; ++i) {
        next.push_back(hist[i].clone());
    }
    hist = keel::move(next);
}

void CommanderWorkbench::SetPanePath(
    keel::usize paneIdx,
    keel::StringRef path,
    keel::StringRef selectEntry
) {
    if (paneIdx >= 2u) {
        return;
    }
    const keel::String base = m_panes[paneIdx].path.empty()
        ? m_vfs->DefaultLeftPath()
        : m_panes[paneIdx].path.clone();
    const keel::String norm = m_vfs->NormalizePath(base.as_ref(), path);
    if (m_panes[paneIdx].path != norm) {
        m_panes[paneIdx].markedNames.clear();
        m_panes[paneIdx].tableState.selectedRows.clear();
    }
    m_panes[paneIdx].path = norm.clone();
    m_panes[paneIdx].pathInput = norm.clone();
    m_panes[paneIdx].needsReload = true;
    RecordPaneHistory(paneIdx, norm.as_ref());
    ReloadPane(paneIdx, selectEntry);
}

void CommanderWorkbench::ReloadAllPanes() {
    ReloadPane(0u);
    ReloadPane(1u);
}

void CommanderWorkbench::SetQuickView(bool enabled) {
    m_quickView = enabled;
    if (enabled) {
        UpdateQuickView();
    }
}

bool CommanderWorkbench::IsEntryMarked(keel::usize paneIdx, keel::StringRef entryName) const noexcept {
    if (paneIdx >= 2u || entryName.empty()) {
        return false;
    }
    const auto& marks = m_panes[paneIdx].markedNames;
    for (keel::usize i = 0u; i < marks.size(); ++i) {
        if (marks[i].as_ref() == entryName) {
            return true;
        }
    }
    return false;
}

void CommanderWorkbench::ToggleMarkEntry(keel::usize paneIdx, keel::StringRef entryName) {
    if (paneIdx >= 2u || entryName.empty()) {
        return;
    }
    auto& marks = m_panes[paneIdx].markedNames;
    for (keel::usize i = 0u; i < marks.size(); ++i) {
        if (marks[i].as_ref() == entryName) {
            marks.erase(i);
            return;
        }
    }
    marks.push_back(keel::String::from(entryName));
}

keel::usize CommanderWorkbench::SelectByMask(
    keel::usize paneIdx,
    keel::StringRef maskPattern,
    bool selectMatches
) {
    if (paneIdx >= 2u) {
        return 0u;
    }
    auto& pane = m_panes[paneIdx];
    keel::usize affected = 0u;
    for (keel::usize i = 0u; i < pane.entries.size(); ++i) {
        const keel::StringRef nm = pane.entries[i].name.as_ref();
        if (!WildcardMatchMultiMaskIcase(maskPattern, nm)) {
            continue;
        }
        const bool already = IsEntryMarked(paneIdx, nm);
        if (selectMatches && !already) {
            pane.markedNames.push_back(keel::String::from(nm));
            ++affected;
        } else if (!selectMatches && already) {
            ToggleMarkEntry(paneIdx, nm);
            ++affected;
        }
    }
    return affected;
}

void CommanderWorkbench::InvertSelection(keel::usize paneIdx) {
    if (paneIdx >= 2u) {
        return;
    }
    auto& pane = m_panes[paneIdx];
    for (keel::usize i = 0u; i < pane.entries.size(); ++i) {
        ToggleMarkEntry(paneIdx, pane.entries[i].name.as_ref());
    }
}

void CommanderWorkbench::ClearSelection(keel::usize paneIdx) {
    if (paneIdx >= 2u) {
        return;
    }
    m_panes[paneIdx].markedNames.clear();
    m_panes[paneIdx].tableState.selectedRows.clear();
}

keel::usize CommanderWorkbench::MarkedCount(keel::usize paneIdx) const noexcept {
    if (paneIdx >= 2u) {
        return 0u;
    }
    keel::usize cnt = 0u;
    const auto& pane = m_panes[paneIdx];
    for (keel::usize i = 0u; i < pane.entries.size(); ++i) {
        if (IsEntryMarked(paneIdx, pane.entries[i].name.as_ref())) {
            ++cnt;
        }
    }
    return cnt;
}

keel::u64 CommanderWorkbench::MarkedBytes(keel::usize paneIdx) const noexcept {
    if (paneIdx >= 2u) {
        return 0u;
    }
    keel::u64 bytes = 0u;
    const auto& pane = m_panes[paneIdx];
    for (keel::usize i = 0u; i < pane.entries.size(); ++i) {
        if (!pane.entries[i].isDir && IsEntryMarked(paneIdx, pane.entries[i].name.as_ref())) {
            bytes += pane.entries[i].size;
        }
    }
    return bytes;
}

void CommanderWorkbench::CollectEffectiveBatchItems(
    keel::usize paneIdx,
    keel::Array<CommanderBatchItem>& out
) const {
    out.clear();
    if (paneIdx >= 2u) {
        return;
    }
    const auto& pane = m_panes[paneIdx];
    const keel::usize parentOffset = HasParentRow(paneIdx) ? 1u : 0u;

    auto pushEntry = [&](const CommanderDirEntry& e) {
        for (keel::usize k = 0u; k < out.size(); ++k) {
            if (out[k].name.as_ref() == e.name.as_ref()) {
                return;
            }
        }
        CommanderBatchItem bi{};
        bi.name = keel::String::from(e.name.as_ref());
        bi.fullPath = m_vfs->JoinPath(pane.path.as_ref(), e.name.as_ref());
        bi.isDir = e.isDir;
        bi.byteSize = e.size;
        out.push_back(keel::move(bi));
    };

    // 1. Explicitly tagged items (`Insert` / `Space` / `*` / `+` mask)
    for (keel::usize i = 0u; i < pane.entries.size(); ++i) {
        if (IsEntryMarked(paneIdx, pane.entries[i].name.as_ref())) {
            pushEntry(pane.entries[i]);
        }
    }

    // 2. Multi-row table selection (`Ctrl+Click` / `Shift+Click` / `Ctrl+A`) when 2+ rows are selected
    if (pane.tableState.selectedRows.size() >= 2u) {
        for (keel::usize s = 0u; s < pane.tableState.selectedRows.size(); ++s) {
            const keel::usize rIdx = pane.tableState.selectedRows[s];
            if (rIdx >= parentOffset && (rIdx - parentOffset) < pane.entries.size()) {
                pushEntry(pane.entries[rIdx - parentOffset]);
            }
        }
    }

    // 3. Fallback to single focused entry
    if (out.empty()) {
        if (const CommanderDirEntry* sel = SelectedEntry(paneIdx)) {
            pushEntry(*sel);
        }
    }
}

bool CommanderWorkbench::OpenViewer(
    keel::StringRef path,
    const keel::Function<void(keel::StringRef msg, bool isError)>& onStatus
) {
    return m_editorModal.OpenViewer(*m_vfs, path, onStatus);
}

bool CommanderWorkbench::OpenEditor(
    keel::StringRef path,
    bool allowCreateNew,
    const keel::Function<void(keel::StringRef msg, bool isError)>& onStatus
) {
    return m_editorModal.OpenEditor(*m_vfs, path, allowCreateNew, onStatus);
}

void CommanderWorkbench::OpenInspector(keel::StringRef path) {
    const keel::String target = m_vfs->NeedsVirtualInspectReader()
        ? keel::String::from(path)
        : m_vfs->ResolveHostInspectPath(path);
    m_inspectSource.InvalidateFile(target.as_ref());
    m_inspectorModal.Open(target.as_ref());
}

void CommanderWorkbench::NavigateEditorTo(keel::usize line1, keel::usize col1) {
    m_editorModal.NavigateTo(line1, col1);
}

void CommanderWorkbench::CloseAllModals() noexcept {
    m_editorModal.Close();
    m_inspectorModal.Close();
}

CommanderMode CommanderWorkbench::ActiveMode() const noexcept {
    if (m_inspectorModal.IsOpen()) {
        return CommanderMode::Inspector;
    }
    return m_editorModal.Mode();
}

bool CommanderWorkbench::IsAnyModalOpen() const noexcept {
    return m_opsModals.IsAnyOpen() ||
           m_editorModal.IsOpen() ||
           m_editorModal.IsDiscardPromptOpen() ||
           m_inspectorModal.IsOpen();
}

void CommanderWorkbench::ApplyConfigLine(keel::StringRef line) {
    if (!line.starts_with("pane0_") && !line.starts_with("pane1_")) {
        return;
    }
    const keel::usize pIdx = (line[4u] == '1') ? 1u : 0u;
    auto& pn = m_panes[pIdx];
    const keel::StringRef kv = line.substr(6u);
    if (kv.starts_with("date=")) pn.showDateModified = (kv.substr(5u).trim() == "1");
    else if (kv.starts_with("type=")) pn.showType = (kv.substr(5u).trim() != "0");
    else if (kv.starts_with("size=")) pn.showSize = (kv.substr(5u).trim() != "0");
    else if (kv.starts_with("hidden=")) pn.showHiddenFiles = (kv.substr(7u).trim() != "0");
    else if (kv.starts_with("sort=")) pn.sortKey = ParseSortKeyConfigToken(kv.substr(5u));
    else if (kv.starts_with("asc=")) pn.sortAsc = (kv.substr(4u).trim() != "0");
    ClampHiddenSortKey(pn.showDateModified, pn.showType, pn.showSize, pn.sortKey);
}

void CommanderWorkbench::AppendConfig(keel::String& outCfg) const {
    for (keel::usize p = 0u; p < 2u; ++p) {
        const auto& pn = m_panes[p];
        outCfg.append(keel::format(
            "pane{}_date={}\npane{}_type={}\npane{}_size={}\npane{}_hidden={}\npane{}_sort={}\npane{}_asc={}\n",
            p, pn.showDateModified ? 1 : 0,
            p, pn.showType ? 1 : 0,
            p, pn.showSize ? 1 : 0,
            p, pn.showHiddenFiles ? 1 : 0,
            p, SortKeyToConfigToken(pn.sortKey),
            p, pn.sortAsc ? 1 : 0
        ).as_ref());
    }
}

bool CommanderWorkbench::HasParentRow(keel::usize paneIdx) const noexcept {
    if (paneIdx >= 2u || !m_vfs) {
        return false;
    }
    return !m_vfs->IsRootPath(m_panes[paneIdx].path.as_ref());
}

bool CommanderWorkbench::IsParentRowSelected(keel::usize paneIdx) const noexcept {
    if (!HasParentRow(paneIdx)) {
        return false;
    }
    return m_panes[paneIdx].tableState.selectedRow == 0;
}

const CommanderDirEntry* CommanderWorkbench::SelectedEntry(keel::usize paneIdx) const noexcept {
    if (paneIdx >= 2u) {
        return nullptr;
    }
    const auto& pane = m_panes[paneIdx];
    const keel::i32 sel = pane.tableState.selectedRow;
    if (sel < 0) {
        return nullptr;
    }
    const keel::usize parentOffset = HasParentRow(paneIdx) ? 1u : 0u;
    if (keel::as<keel::usize>(sel) < parentOffset) {
        return nullptr;
    }
    const keel::usize idx = keel::as<keel::usize>(sel) - parentOffset;
    if (idx >= pane.entries.size()) {
        return nullptr;
    }
    return &pane.entries[idx];
}

bool CommanderWorkbench::IsInspectableFile(keel::StringRef path) const noexcept {
    return guikit::inspector::FileInspectSource::IsRichInspectableFile(path);
}

void CommanderWorkbench::RebuildPaneView(keel::usize paneIdx, keel::StringRef selectEntry) {
    if (paneIdx >= 2u) {
        return;
    }
    auto& pane = m_panes[paneIdx];

    keel::FixedString<192> keepName{};
    if (!selectEntry.empty()) {
        keepName.assign(selectEntry);
    } else if (const CommanderDirEntry* curSel = SelectedEntry(paneIdx)) {
        keepName = curSel->name;
    }
    const bool wasParentSelected = selectEntry.empty() && IsParentRowSelected(paneIdx);

    pane.entries.clear();
    pane.dirCount = 0u;
    pane.fileCount = 0u;
    pane.totalFileBytes = 0u;

    for (keel::usize i = 0u; i < pane.rawEntries.size(); ++i) {
        const CommanderDirEntry& re = pane.rawEntries[i];
        if (!pane.showHiddenFiles && IsHiddenFileName(re.name.as_ref())) {
            continue;
        }
        pane.entries.push_back(re);
        if (re.isDir) {
            ++pane.dirCount;
        } else {
            ++pane.fileCount;
            pane.totalFileBytes += re.size;
        }
    }
    SortCommanderEntries(pane.entries, pane.sortKey, pane.sortAsc);

    // Prune marked names that no longer exist after directory reload or hidden-file filter change
    for (keel::usize m = pane.markedNames.size(); m > 0u; --m) {
        bool exists = false;
        for (keel::usize i = 0u; i < pane.entries.size(); ++i) {
            if (pane.entries[i].name.as_ref() == pane.markedNames[m - 1u].as_ref()) {
                exists = true;
                break;
            }
        }
        if (!exists) {
            pane.markedNames.erase(m - 1u);
        }
    }

    const keel::usize parentOffset = HasParentRow(paneIdx) ? 1u : 0u;
    const keel::usize totalRows = parentOffset + pane.entries.size();
    if (wasParentSelected && parentOffset > 0u) {
        pane.tableState.selectedRow = 0;
    } else if (!keepName.empty()) {
        for (keel::usize i = 0u; i < pane.entries.size(); ++i) {
            if (pane.entries[i].name.as_ref() == keepName.as_ref()) {
                pane.tableState.selectedRow = keel::as<keel::i32>(parentOffset + i);
                break;
            }
        }
    }
    if (pane.tableState.selectedRow >= keel::as<keel::i32>(totalRows)) {
        pane.tableState.selectedRow = (totalRows == 0u) ? -1 : keel::as<keel::i32>(totalRows - 1u);
    }
    if (pane.tableState.selectedRow < 0 && totalRows > 0u) {
        pane.tableState.selectedRow = 0;
    }
    if (m_quickView && paneIdx == m_activePane) {
        UpdateQuickView();
    }
}

void CommanderWorkbench::ReloadPane(keel::usize paneIdx, keel::StringRef selectEntry) {
    if (paneIdx >= 2u) {
        return;
    }
    auto& pane = m_panes[paneIdx];
    pane.needsReload = false;
    pane.errorMsg.clear();
    pane.rawEntries.clear();
    pane.pathInput = pane.path.clone();

    const keel::Error e = m_vfs->ListDir(pane.path.as_ref(), pane.rawEntries);
    if (e.is_err()) {
        pane.errorMsg = keel::format(
            "Cannot open {} (error {})",
            pane.path.as_ref(),
            keel::as<keel::i32>(e.code)
        );
    }
    RebuildPaneView(paneIdx, selectEntry);
}

void CommanderWorkbench::NavigateUp(keel::usize paneIdx) {
    if (!HasParentRow(paneIdx)) {
        return;
    }
    const keel::String cur = m_panes[paneIdx].path.clone();
    const keel::String childName = keel::String::from(keel::path_basename(cur.as_ref()));
    const keel::String par = m_vfs->ParentPath(cur.as_ref());
    SetPanePath(paneIdx, par.as_ref(), childName.as_ref());
}

void CommanderWorkbench::SwapPanes() {
    const keel::String p0 = m_panes[0].path.clone();
    const keel::String p1 = m_panes[1].path.clone();
    const keel::i32 sel0 = m_panes[0].tableState.selectedRow;
    const keel::i32 sel1 = m_panes[1].tableState.selectedRow;
    SetPanePath(0u, p1.as_ref());
    SetPanePath(1u, p0.as_ref());
    m_panes[0].tableState.selectedRow = sel1;
    m_panes[1].tableState.selectedRow = sel0;
    m_activePane = 1u - m_activePane;
    if (m_quickView) {
        UpdateQuickView();
    }
}

void CommanderWorkbench::UpdateQuickView() {
    const auto& pane = m_panes[m_activePane];
    if (IsParentRowSelected(m_activePane)) {
        const keel::String par = m_vfs->ParentPath(pane.path.as_ref());
        m_quickViewPath = par.clone();
        m_quickViewText = keel::format("Parent directory: {}", par.as_ref());
        return;
    }
    const CommanderDirEntry* entry = SelectedEntry(m_activePane);
    if (!entry) {
        m_quickViewPath.clear();
        m_quickViewText = keel::String::from("(no item selected)");
        return;
    }
    const keel::String full = m_vfs->JoinPath(pane.path.as_ref(), entry->name.as_ref());
    m_quickViewPath = full.clone();
    if (entry->isDir) {
        keel::Array<CommanderDirEntry> sub{};
        if (m_vfs->ListDir(full.as_ref(), sub).is_ok()) {
            keel::usize dCnt = 0u;
            keel::usize fCnt = 0u;
            keel::u64 fBytes = 0u;
            for (keel::usize i = 0u; i < sub.size(); ++i) {
                if (sub[i].isDir) ++dCnt;
                else {
                    ++fCnt;
                    fBytes += sub[i].size;
                }
            }
            char szBuf[40]{};
            m_quickViewText = keel::format(
                "Directory: {}\nSubdirectories: {}\nFiles: {} ({})\n",
                full.as_ref(),
                dCnt,
                fCnt,
                FormatBytesCompact(fBytes, szBuf, sizeof(szBuf))
            );
        } else {
            m_quickViewText = keel::format("Directory: {}", full.as_ref());
        }
        return;
    }
    if (m_vfs->ReadTextPreview(full.as_ref(), 16384u, m_quickViewText).is_err()) {
        m_quickViewText = keel::String::from("(cannot read file)");
    }
}

void CommanderWorkbench::ActivateRow(
    keel::usize paneIdx,
    keel::usize tableRowIdx,
    const CommanderHostHooks& hooks
) {
    if (paneIdx >= 2u) {
        return;
    }
    auto& pane = m_panes[paneIdx];
    m_activePane = paneIdx;
    if (HasParentRow(paneIdx) && tableRowIdx == 0u) {
        NavigateUp(paneIdx);
        return;
    }
    const keel::usize parentOffset = HasParentRow(paneIdx) ? 1u : 0u;
    if (tableRowIdx < parentOffset) {
        return;
    }
    const keel::usize entryIdx = tableRowIdx - parentOffset;
    if (entryIdx >= pane.entries.size()) {
        return;
    }
    const auto& entry = pane.entries[entryIdx];
    const keel::String full = m_vfs->JoinPath(pane.path.as_ref(), entry.name.as_ref());
    if (entry.isDir) {
        pane.tableState.selectedRow = 0;
        SetPanePath(paneIdx, full.as_ref());
        return;
    }

    // Executable binaries / drivers via host hook (note: `.m` scripts open in Editor on Enter, and Run on F9!)
    if (!HasExtensionIcase(entry.name.as_ref(), ".m") &&
        hooks.canRunFile && hooks.onRunFile && hooks.canRunFile(full.as_ref())) {
        hooks.onRunFile(full.as_ref(), pane.path.as_ref());
        return;
    }

    // Inspectable data/audio/image/DICOM/tabular files -> direct guikit::inspector::InspectorModal!
    if (IsInspectableFile(full.as_ref())) {
        OpenInspector(full.as_ref());
        return;
    }

    keel::discard(OpenEditor(full.as_ref(), false, hooks.onStatus));
}

void CommanderWorkbench::TriggerRunSelected(const CommanderHostHooks& hooks) {
    const CommanderDirEntry* entry = SelectedEntry(m_activePane);
    if (!entry || entry->isDir) {
        if (hooks.onStatus) {
            hooks.onStatus("Select an executable or script file to run (F9)", false);
        }
        return;
    }
    const auto& pane = m_panes[m_activePane];
    const keel::String full = m_vfs->JoinPath(pane.path.as_ref(), entry->name.as_ref());
    if (hooks.onRunFile && (!hooks.canRunFile || hooks.canRunFile(full.as_ref()))) {
        hooks.onRunFile(full.as_ref(), pane.path.as_ref());
        return;
    }
    if (hooks.onStatus) {
        hooks.onStatus("Selected file has no registered runner", true);
    }
}

void CommanderWorkbench::TriggerView(const CommanderHostHooks& hooks) {
    const CommanderDirEntry* entry = SelectedEntry(m_activePane);
    if (!entry) {
        if (hooks.onStatus) hooks.onStatus("Select a file to view or inspect (F3)", false);
        return;
    }
    if (entry->isDir) {
        SetQuickView(!m_quickView);
        return;
    }
    const keel::String full = m_vfs->JoinPath(m_panes[m_activePane].path.as_ref(), entry->name.as_ref());
    if (IsInspectableFile(full.as_ref()) || !m_vfs->NeedsVirtualInspectReader()) {
        OpenInspector(full.as_ref());
        return;
    }
    keel::discard(OpenViewer(full.as_ref(), hooks.onStatus));
}

void CommanderWorkbench::TriggerEdit(const CommanderHostHooks& hooks) {
    const CommanderDirEntry* entry = SelectedEntry(m_activePane);
    if (!entry || entry->isDir) {
        if (hooks.onStatus) hooks.onStatus("Select a file to edit (F4) or press Shift+F4 for a new file", false);
        return;
    }
    const keel::String full = m_vfs->JoinPath(m_panes[m_activePane].path.as_ref(), entry->name.as_ref());
    keel::discard(OpenEditor(full.as_ref(), false, hooks.onStatus));
}

void CommanderWorkbench::TriggerNewFile() {
    m_opsModals.OpenNewFile("script.m");
}

void CommanderWorkbench::TriggerCopy(const CommanderHostHooks& hooks) {
    keel::Array<CommanderBatchItem> batch{};
    CollectEffectiveBatchItems(m_activePane, batch);
    if (batch.empty()) {
        if (hooks.onStatus) hooks.onStatus("Select one or more items to copy (F5)", false);
        return;
    }
    const keel::usize dstPane = 1u - m_activePane;
    if (batch.size() > 1u || MarkedCount(m_activePane) > 0u) {
        m_opsModals.OpenBatchCopy(batch.as_ref(), m_panes[dstPane].path.as_ref());
        return;
    }
    const auto& item = batch[0];
    const keel::String dstDefault = m_vfs->JoinPath(m_panes[dstPane].path.as_ref(), item.name.as_ref());
    m_opsModals.OpenCopy(item.name.as_ref(), item.fullPath.as_ref(), item.isDir, dstDefault.as_ref());
}

void CommanderWorkbench::TriggerRenMov(const CommanderHostHooks& hooks) {
    keel::Array<CommanderBatchItem> batch{};
    CollectEffectiveBatchItems(m_activePane, batch);
    if (batch.empty()) {
        if (hooks.onStatus) hooks.onStatus("Select one or more items to rename or move (F6)", false);
        return;
    }
    const keel::usize dstPane = 1u - m_activePane;
    if (batch.size() > 1u) {
        m_opsModals.OpenBatchMove(batch.as_ref(), m_panes[dstPane].path.as_ref());
        return;
    }
    const auto& item = batch[0];
    const keel::String dstDefault = (m_panes[dstPane].path != m_panes[m_activePane].path)
        ? m_vfs->JoinPath(m_panes[dstPane].path.as_ref(), item.name.as_ref())
        : item.name.clone();
    m_opsModals.OpenRenMov(item.name.as_ref(), item.fullPath.as_ref(), item.isDir, dstDefault.as_ref());
}

void CommanderWorkbench::TriggerMkdir() {
    m_opsModals.OpenMkdir();
}

void CommanderWorkbench::TriggerDelete(const CommanderHostHooks& hooks) {
    keel::Array<CommanderBatchItem> batch{};
    CollectEffectiveBatchItems(m_activePane, batch);
    if (batch.empty()) {
        if (hooks.onStatus) hooks.onStatus("Select one or more items to delete (F8)", false);
        return;
    }
    if (batch.size() > 1u || MarkedCount(m_activePane) > 0u) {
        m_opsModals.OpenBatchDelete(batch.as_ref());
        return;
    }
    const auto& item = batch[0];
    m_opsModals.OpenDelete(item.name.as_ref(), item.fullPath.as_ref(), item.isDir);
}

void CommanderWorkbench::TriggerPin(const CommanderHostHooks& hooks) {
    if (!hooks.onPinShortcut) {
        return;
    }
    const auto& pane = m_panes[m_activePane];
    const CommanderDirEntry* entry = SelectedEntry(m_activePane);
    if (!entry) {
        return;
    }
    const keel::String full = m_vfs->JoinPath(pane.path.as_ref(), entry->name.as_ref());
    hooks.onPinShortcut(full.as_ref(), entry->isDir, pane.path.as_ref());
}

void CommanderWorkbench::HandleShortcuts(
    guikit::Context& ui,
    bool externalModalOpen,
    const CommanderHostHooks& hooks
) {
    if (externalModalOpen || IsAnyModalOpen()) {
        return;
    }
    if (m_panes[0].isEditingAddress || m_panes[1].isEditingAddress) {
        return;
    }

    const auto mods = ui.GetKeyModifiers();
    if (!mods.Any()) {
        if (ui.IsKeyPressed(guikit::Key::Tab)) {
            m_activePane = 1u - m_activePane;
            if (m_quickView) UpdateQuickView();
            return;
        }
        if (ui.IsKeyPressed(guikit::Key::Backspace)) {
            NavigateUp(m_activePane);
            return;
        }
        if (ui.IsKeyPressed(guikit::Key::Enter) || ui.IsKeyPressed(guikit::Key::NumpadEnter)) {
            const keel::i32 sel = m_panes[m_activePane].tableState.selectedRow;
            if (sel >= 0) ActivateRow(m_activePane, keel::as<keel::usize>(sel), hooks);
            return;
        }
        if (ui.IsKeyPressed(guikit::Key::F3)) { TriggerView(hooks); return; }
        if (ui.IsKeyPressed(guikit::Key::F4)) { TriggerEdit(hooks); return; }
        if (ui.IsKeyPressed(guikit::Key::F5)) { TriggerCopy(hooks); return; }
        if (ui.IsKeyPressed(guikit::Key::F6)) { TriggerRenMov(hooks); return; }
        if (ui.IsKeyPressed(guikit::Key::F7)) { TriggerMkdir(); return; }
        if (ui.IsKeyPressed(guikit::Key::F8) || ui.IsKeyPressed(guikit::Key::Delete)) {
            TriggerDelete(hooks);
            return;
        }
        if (ui.IsKeyPressed(guikit::Key::F9)) { TriggerRunSelected(hooks); return; }
        if (ui.IsKeyPressed(guikit::Key::Insert) || ui.IsKeyPressed(guikit::Key::Space)) {
            const bool advance = ui.IsKeyPressed(guikit::Key::Insert);
            if (const CommanderDirEntry* selE = SelectedEntry(m_activePane)) {
                ToggleMarkEntry(m_activePane, selE->name.as_ref());
            }
            if (advance) {
                auto& pn = m_panes[m_activePane];
                const keel::usize tot = (HasParentRow(m_activePane) ? 1u : 0u) + pn.entries.size();
                if (pn.tableState.selectedRow >= 0 && keel::as<keel::usize>(pn.tableState.selectedRow + 1) < tot) {
                    ++pn.tableState.selectedRow;
                    pn.tableState.selectedRows.clear();
                    if (m_quickView) UpdateQuickView();
                }
            }
            return;
        }
        if (ui.IsKeyPressed(guikit::Key::NumpadMultiply)) {
            InvertSelection(m_activePane);
            return;
        }
        if (ui.IsKeyPressed(guikit::Key::NumpadAdd) || ui.IsKeyPressed(guikit::Key::Equal)) {
            m_opsModals.OpenSelectMask(true);
            return;
        }
        if (ui.IsKeyPressed(guikit::Key::NumpadSubtract) || ui.IsKeyPressed(guikit::Key::Minus)) {
            m_opsModals.OpenSelectMask(false);
            return;
        }
    } else if (mods.shift && !mods.ctrl && !mods.alt) {
        if (ui.IsKeyPressed(guikit::Key::F4)) {
            TriggerNewFile();
            return;
        }
        if (ui.IsKeyPressed(guikit::Key::Equal)) { // '+'
            m_opsModals.OpenSelectMask(true);
            return;
        }
        if (ui.IsKeyPressed(guikit::Key::Digit8)) { // '*'
            InvertSelection(m_activePane);
            return;
        }
    } else if (mods.IsPrimary() && !mods.shift && !mods.alt) {
        if (ui.IsKeyPressed(guikit::Key::Q)) {
            SetQuickView(!m_quickView);
            return;
        }
        if (ui.IsKeyPressed(guikit::Key::U)) {
            SwapPanes();
            return;
        }
        if (ui.IsKeyPressed(guikit::Key::R)) {
            RefreshVolumes();
            ReloadAllPanes();
            if (hooks.onStatus) hooks.onStatus("Commander refreshed", false);
            return;
        }
    }
}

void CommanderWorkbench::RenderPanels(guikit::Context& ui, const CommanderHostHooks& hooks) {
    using namespace guikit;

    auto renderPane = [&](keel::usize paneIdx) {
        auto scope = ui.IdScope((paneIdx == 0u) ? "commander_left_pane" : "commander_right_pane");
        keel::discard(scope);
        auto& pane = m_panes[paneIdx];
        const bool isActive = (m_activePane == paneIdx);
        auto col = Column(ui, ColumnOptions{
            .gap = 0.0f,
            .padding = Padding::All(0.0f),
            .width = SizeMode::Stretch,
            .height = SizeMode::Stretch,
        });
        keel::discard(col);

        // Build breadcrumb segments supporting both `/` roots and `C:/` drive roots
        keel::Array<AddressBarSegment> segments{};
        keel::Array<keel::String> segPrefixes{};
        keel::Array<keel::StringRef> segNames{};

        keel::StringRef rem = pane.path.as_ref();
        keel::String accum{};
        if (rem.size() >= 2u && rem[1] == ':') {
            const keel::StringRef drv = rem.substr(0u, 2u);
            accum = keel::format("{}/", drv);
            segments.push_back(AddressBarSegment{.text = drv, .icon = Icon::Folder(), .tooltip = accum.as_ref()});
            segPrefixes.push_back(accum.clone());
            segNames.push_back(drv);
            rem = rem.substr(2u);
            while (!rem.empty() && (rem.front() == '/' || rem.front() == '\\')) {
                rem.remove_prefix(1u);
            }
        } else {
            accum = keel::String::from("/");
            segments.push_back(AddressBarSegment{.text = "/", .icon = Icon::Folder(), .tooltip = "/"});
            segPrefixes.push_back(accum.clone());
            segNames.push_back("/");
            while (!rem.empty() && rem.front() == '/') {
                rem.remove_prefix(1u);
            }
        }

        while (!rem.empty()) {
            const keel::usize sl = rem.find('/');
            const keel::StringRef part = (sl == keel::kInvalidIndex) ? rem : rem.substr(0u, sl);
            rem = (sl == keel::kInvalidIndex) ? keel::StringRef{} : rem.substr(sl + 1u);
            if (part.empty()) continue;
            accum = m_vfs->JoinPath(accum.as_ref(), part);
            segments.push_back(AddressBarSegment{.text = part, .tooltip = accum.as_ref()});
            segPrefixes.push_back(accum.clone());
            segNames.push_back(part);
        }

        keel::Array<keel::StringRef> histRefs{};
        for (keel::usize i = 0u; i < pane.history.size(); ++i) {
            histRefs.push_back(pane.history[i].as_ref());
        }
        for (keel::usize v = 0u; v < m_volumes.size(); ++v) {
            const keel::StringRef vp = m_volumes[v].rootPath.as_ref();
            bool seen = false;
            for (keel::usize i = 0u; i < histRefs.size(); ++i) {
                if (histRefs[i] == vp) { seen = true; break; }
            }
            if (!seen) histRefs.push_back(vp);
        }

        keel::Array<AddressBarHistoryItem> histItems{};
        histItems.reserve(histRefs.size());
        for (keel::usize i = 0u; i < histRefs.size(); ++i) {
            histItems.push_back(AddressBarHistoryItem{.text = histRefs[i], .icon = Icon::Folder()});
        }

        ICommanderVfs* vfsPtr = m_vfs;
        AddressBarCallbacks addrCbs{};
        addrCbs.onChildren = [vfsPtr, &segPrefixes, &segNames](
                                 keel::usize segIdx,
                                 keel::Array<AddressBarEntry>& outEntries
                             ) {
            outEntries.clear();
            if (segIdx >= segPrefixes.size()) return;
            keel::Array<CommanderDirEntry> children{};
            if (vfsPtr->ListDir(segPrefixes[segIdx].as_ref(), children).is_err()) return;
            SortCommanderEntries(children);
            const keel::StringRef nextSeg = (segIdx + 1u < segNames.size()) ? segNames[segIdx + 1u] : keel::StringRef{};
            for (keel::usize i = 0u; i < children.size(); ++i) {
                if (!children[i].isDir) continue;
                AddressBarEntry ae{};
                ae.text = keel::String::from(children[i].name.as_ref());
                ae.value = vfsPtr->JoinPath(segPrefixes[segIdx].as_ref(), children[i].name.as_ref());
                ae.icon = Icon::Folder();
                ae.active = (!nextSeg.empty() && children[i].name.as_ref() == nextSeg);
                outEntries.push_back(keel::move(ae));
            }
        };
        addrCbs.onComplete = [vfsPtr, &pane](keel::StringRef query, keel::Array<AddressBarEntry>& outCompletions) {
            outCompletions.clear();
            const keel::String fullQuery = query.empty()
                ? pane.path.clone()
                : vfsPtr->NormalizePath(pane.path.as_ref(), query);
            const keel::StringRef qRef = fullQuery.as_ref();
            keel::usize lastSlash = keel::kInvalidIndex;
            for (keel::usize i = 0u; i < qRef.size(); ++i) {
                if (qRef[i] == '/') lastSlash = i;
            }
            const keel::String dirPart = (lastSlash == keel::kInvalidIndex)
                ? pane.path.clone()
                : (lastSlash == 0u ? keel::String::from("/") : keel::String::from(qRef.substr(0u, lastSlash + 1u)));
            const keel::StringRef prefix = (lastSlash == keel::kInvalidIndex)
                ? qRef
                : qRef.substr(lastSlash + 1u);
            keel::Array<CommanderDirEntry> items{};
            if (vfsPtr->ListDir(dirPart.as_ref(), items).is_err()) return;
            SortCommanderEntries(items);
            for (keel::usize i = 0u; i < items.size(); ++i) {
                if (!StartsWithAsciiIcase(items[i].name.as_ref(), prefix)) continue;
                const keel::String candidate = vfsPtr->JoinPath(dirPart.as_ref(), items[i].name.as_ref());
                AddressBarEntry ce{};
                ce.text = candidate.clone();
                ce.value = candidate.clone();
                ce.tabValue = candidate.clone();
                if (items[i].isDir && !ce.tabValue.as_ref().ends_with("/")) {
                    ce.tabValue.push_back('/');
                }
                ce.suffix = items[i].isDir ? keel::String::from("DIR") : keel::String{};
                ce.icon = items[i].isDir ? Icon::Folder() : Icon{};
                outCompletions.push_back(keel::move(ce));
            }
        };

        AddressBarResult addrRes{};
        keel::Optional<keel::String> pendingVolRoot{};
        if (auto tb = Toolbar(ui, ToolbarOptions{
            .style = ToolbarStyle::Header,
            .overflow = ToolbarOverflow::AutoCompact,
            .padding = Padding::Symmetric(6.0f, 4.0f),
            .size = UiSize::Sm,
        })) {
            // Compact OS Drive / Volume Switcher Dropdown when 2+ volumes exist
            if (m_volumes.size() >= 2u) {
                keel::StringRef activeVolLbl = m_volumes[0].label.as_ref();
                keel::usize activeVolIdx = 0u;
                for (keel::usize v = 0u; v < m_volumes.size(); ++v) {
                    if (StartsWithAsciiIcase(pane.path.as_ref(), m_volumes[v].rootPath.as_ref())) {
                        activeVolLbl = m_volumes[v].label.as_ref();
                        activeVolIdx = v;
                        break;
                    }
                }
                keel::Array<ContextMenuItem> volMenuItems{};
                volMenuItems.reserve(m_volumes.size());
                char freeBuf[40]{};
                for (keel::usize v = 0u; v < m_volumes.size(); ++v) {
                    const auto& vol = m_volumes[v];
                    const keel::String lbl = vol.freeBytes > 0u
                        ? keel::format("{}  ({})", vol.label.as_ref(), FormatBytesCompact(vol.freeBytes, freeBuf, sizeof(freeBuf)))
                        : keel::String::from(vol.label.as_ref());
                    ContextMenuItem item{};
                    item.text = ui.AllocString(lbl.as_ref());
                    item.icon = Icon::Folder();
                    item.hasCheck = true;
                    item.checked = (v == activeVolIdx);
                    volMenuItems.push_back(item);
                }
                const auto volDrop = tb.Dropdown({
                    .text = activeVolLbl,
                    .trailingIcon = Icon::ChevronDown(),
                    .tooltip = "Switch drive / mounted volume",
                    .collapsible = false,
                }, volMenuItems.as_ref());
                if (volDrop.clickedIndex >= 0 && keel::as<keel::usize>(volDrop.clickedIndex) < m_volumes.size()) {
                    pendingVolRoot = m_volumes[keel::as<keel::usize>(volDrop.clickedIndex)].rootPath.clone();
                }
            }

            addrRes = AddressBar(
                ui,
                pane.pathInput,
                segments.as_ref(),
                histItems.as_ref(),
                keel::move(addrCbs),
                AddressBarOptions{
                    .placeholder = "Path...",
                    .emptyChildrenText = "No subdirectories",
                    .showTrailingSeparator = true,
                    .size = UiSize::Sm,
                    .width = SizeMode::Stretch,
                }
            );
        }

        if (pendingVolRoot.has_value()) {
            m_activePane = paneIdx;
            SetPanePath(paneIdx, pendingVolRoot.value().as_ref());
        }

        pane.isEditingAddress = addrRes.isEditing;
        if (addrRes.isEditing || addrRes.response.clicked) {
            m_activePane = paneIdx;
        }
        if (addrRes.clickedSegment.has_value() && *addrRes.clickedSegment < segPrefixes.size()) {
            m_activePane = paneIdx;
            SetPanePath(paneIdx, segPrefixes[*addrRes.clickedSegment].as_ref());
        } else if (addrRes.childSegment.has_value() && !addrRes.selectedChildValue.empty()) {
            m_activePane = paneIdx;
            SetPanePath(paneIdx, addrRes.selectedChildValue);
        } else if (addrRes.selectedHistory.has_value() && *addrRes.selectedHistory < histRefs.size()) {
            m_activePane = paneIdx;
            SetPanePath(paneIdx, histRefs[*addrRes.selectedHistory]);
        } else if (addrRes.submittedText) {
            m_activePane = paneIdx;
            const keel::String dest = m_vfs->NormalizePath(pane.path.as_ref(), pane.pathInput.as_ref());
            SetPanePath(paneIdx, dest.as_ref());
        }

        if (!pane.errorMsg.empty()) {
            Text(ui, pane.errorMsg.as_ref(), TextOptions{.role = TextRole::BodySmall, .variant = UiVariant::Danger});
        }

        const bool hasExtraCols = pane.showDateModified || pane.showType || pane.showSize;
        TableColumn cols[4]{};
        CommanderSortKey colKeys[4]{};
        keel::usize colCount = 0u;
        cols[colCount] = TableColumn{
            .title = "Name",
            .flex = 2.6f,
            .minWidth = 110.0f,
            .sortable = true,
            .resizable = hasExtraCols,
        };
        colKeys[colCount++] = CommanderSortKey::Name;

        if (pane.showDateModified) {
            cols[colCount] = TableColumn{
                .title = "Date Modified",
                .width = 128.0f,
                .minWidth = 92.0f,
                .sortable = true,
            };
            colKeys[colCount++] = CommanderSortKey::DateModified;
        }
        if (pane.showType) {
            cols[colCount] = TableColumn{
                .title = "Type",
                .width = 68.0f,
                .minWidth = 54.0f,
                .align = Alignment::Center,
                .sortable = true,
            };
            colKeys[colCount++] = CommanderSortKey::Type;
        }
        if (pane.showSize) {
            cols[colCount] = TableColumn{
                .title = "Size",
                .width = 92.0f,
                .minWidth = 68.0f,
                .align = Alignment::End,
                .sortable = true,
            };
            colKeys[colCount++] = CommanderSortKey::Size;
        }

        keel::i32 resolvedSortCol = -1;
        for (keel::usize ci = 0u; ci < colCount; ++ci) {
            if (colKeys[ci] == pane.sortKey) {
                resolvedSortCol = keel::as<keel::i32>(ci);
                break;
            }
        }
        pane.tableState.sortColumn = resolvedSortCol;
        pane.tableState.sortDirection = (resolvedSortCol >= 0)
            ? (pane.sortAsc ? TableSortDirection::Ascending : TableSortDirection::Descending)
            : TableSortDirection::None;

        const bool hasParent = HasParentRow(paneIdx);
        const keel::usize parentOffset = hasParent ? 1u : 0u;
        const keel::usize totalRows = parentOffset + pane.entries.size();

        enum class PaneMenuCmd : keel::u8 {
            None = 0u,
            ActivateRow,
            InspectRow,
            RunRow,
            OpenInIdeRow,
            GoParent,
            ViewRow,
            EditRow,
            CopyRow,
            RenMovRow,
            DeleteRow,
            PinRow,
            ToggleMarkRow,
            SelectByMask,
            DeselectByMask,
            InvertMarks,
            ClearMarks,
            NewFile,
            NewFolder,
            Refresh,
            CopyText,
        };
        PaneMenuCmd pendingCmd = PaneMenuCmd::None;
        keel::usize pendingRowIdx = 0u;
        keel::String pendingText{};
        bool needRebuildView = false;

        auto emitColumnsItems = [&](MenuScope& menu) {
            if (menu.Checkbox("Date Modified", pane.showDateModified, {.keepOpen = true})) {
                ClampHiddenSortKey(pane.showDateModified, pane.showType, pane.showSize, pane.sortKey);
                needRebuildView = true;
            }
            if (menu.Checkbox("Type", pane.showType, {.keepOpen = true})) {
                ClampHiddenSortKey(pane.showDateModified, pane.showType, pane.showSize, pane.sortKey);
                needRebuildView = true;
            }
            if (menu.Checkbox("Size", pane.showSize, {.keepOpen = true})) {
                ClampHiddenSortKey(pane.showDateModified, pane.showType, pane.showSize, pane.sortKey);
                needRebuildView = true;
            }
            menu.Separator();
            if (menu.Checkbox("Hidden Files", pane.showHiddenFiles, {.keepOpen = true})) {
                needRebuildView = true;
            }
        };

        auto emitSortItems = [&](MenuScope& menu) {
            const CommanderSortKey prevKey = pane.sortKey;
            const bool prevAsc = pane.sortAsc;
            keel::discard(menu.Radio("Name", pane.sortKey, CommanderSortKey::Name));
            keel::discard(menu.Radio("Date Modified", pane.sortKey, CommanderSortKey::DateModified));
            keel::discard(menu.Radio("Type", pane.sortKey, CommanderSortKey::Type));
            keel::discard(menu.Radio("Size", pane.sortKey, CommanderSortKey::Size));
            menu.Separator();
            keel::discard(menu.Radio("Ascending", pane.sortAsc, true));
            keel::discard(menu.Radio("Descending", pane.sortAsc, false));
            if (pane.sortKey != prevKey || pane.sortAsc != prevAsc) {
                EnsureSortColumnVisible(pane.sortKey, pane.showDateModified, pane.showType, pane.showSize);
                needRebuildView = true;
            }
        };

        auto resetPaneColumnsToDefault = [&]() {
            pane.showDateModified = false;
            pane.showType = true;
            pane.showSize = true;
            pane.showHiddenFiles = true;
            pane.sortKey = CommanderSortKey::Name;
            pane.sortAsc = true;
            pane.tableState.columnOrder.clear();
            ++pane.tableResetRev;
            needRebuildView = true;
        };

        auto emitViewSubmenus = [&](MenuScope& menu) {
            if (auto showSub = menu.SubMenu("Show")) {
                emitColumnsItems(showSub);
                showSub.Separator();
                if (showSub.Item("Reset Default Columns")) {
                    resetPaneColumnsToDefault();
                }
            }
            if (auto sortSub = menu.SubMenu("Sort By")) {
                emitSortItems(sortSub);
            }
        };

        static constexpr keel::f32 kTableHeaderH = 26.0f;
        Rect tblRect{};
        Id tblId = Id::Null();
        bool rowRightClicked = false;

        {
            auto revScope = ui.IdScope(pane.tableResetRev);
            keel::discard(revScope);
            auto tbl = Table(ui, pane.tableState, keel::ArrayRef<TableColumn>(cols, colCount), TableOptions{
                .totalRows = totalRows,
                .headerHeight = kTableHeaderH,
                .multiSelect = true,
                .emptyText = "(empty directory)",
                .size = UiSize::Sm,
                .height = SizeMode::Stretch,
                .border = Border{.width = 0.0f, .radius = 0.0f},
            });
            tblRect = tbl.GetResponse().rect;
            tblId = tbl.GetResponse().id;

            if (tbl.SortChanged() && tbl.SortedColumn() >= 0 && keel::as<keel::usize>(tbl.SortedColumn()) < colCount) {
                pane.sortKey = colKeys[keel::as<keel::usize>(tbl.SortedColumn())];
                pane.sortAsc = (tbl.SortDirection() != TableSortDirection::Descending);
                needRebuildView = true;
            }
            if (tbl.SelectionChanged() || tbl.ClickedRow() >= 0) {
                m_activePane = paneIdx;
                if (m_quickView) UpdateQuickView();
            }
            const keel::usize visStart = tbl.FirstVisibleRow();
            const keel::usize visEnd = tbl.EndVisibleRow() < totalRows ? tbl.EndVisibleRow() : totalRows;
            for (keel::usize rIdx = visStart; rIdx < visEnd; ++rIdx) {
                if (hasParent && rIdx == 0u) {
                    auto row = tbl.Row(rIdx);
                    if (!row) continue;
                    tbl.TextCell("..");
                    if (pane.showDateModified) tbl.TextCell("-");
                    if (pane.showType) tbl.TextCell("UP");
                    if (pane.showSize) tbl.TextCell("<UP>");
                    const Response upRes = row.GetResponse();
                    if (upRes.rightClicked) {
                        rowRightClicked = true;
                        m_activePane = paneIdx;
                        pane.tableState.selectedRow = 0;
                        if (m_quickView) UpdateQuickView();
                    }
                    if (auto upMenu = ContextMenuOnRightClick(ui, upRes, {.size = UiSize::Sm})) {
                        tbl.HighlightRow(rIdx);
                        if (upMenu.Item("Open Parent Folder", {.icon = Icon::ArrowUp()})) {
                            pendingCmd = PaneMenuCmd::GoParent;
                        }
                        upMenu.Separator();
                        emitViewSubmenus(upMenu);
                    }
                    continue;
                }

                const auto& e = pane.entries[rIdx - parentOffset];
                const bool isMarked = IsEntryMarked(paneIdx, e.name.as_ref());
                TableRowOptions rowOpts{};
                if (isMarked) {
                    rowOpts.tint = UiVariant::Warning;
                }
                auto row = tbl.Row(rIdx, rowOpts);
                if (!row) continue;

                char dtBuf[32]{};
                char szBuf[40]{};
                tbl.TextCell(isMarked
                    ? ui.Format("\xE2\x97\x8F {}", e.name.as_ref())
                    : e.name.as_ref());
                if (pane.showDateModified) {
                    tbl.TextCell(FormatMtimeShort(e.mtimeNs, dtBuf, sizeof(dtBuf)));
                }
                if (pane.showType) {
                    tbl.TextCell(ClassifyEntryTypeLabel(e));
                }
                if (pane.showSize) {
                    tbl.TextCell(e.isDir ? keel::StringRef("<DIR>") : FormatBytesCompact(e.size, szBuf, sizeof(szBuf)));
                }

                const Response rowRes = row.GetResponse();
                if (rowRes.rightClicked) {
                    rowRightClicked = true;
                    m_activePane = paneIdx;
                    pane.tableState.selectedRow = keel::as<keel::i32>(rIdx);
                    if (m_quickView) UpdateQuickView();
                }
                if (auto rMenu = ContextMenuOnRightClick(ui, rowRes, {.size = UiSize::Sm})) {
                    tbl.HighlightRow(rIdx);
                    const keel::String fullEntryPath = m_vfs->JoinPath(pane.path.as_ref(), e.name.as_ref());
                    const bool isInspect = !e.isDir && IsInspectableFile(fullEntryPath.as_ref());
                    const bool canRun = !e.isDir && hooks.onRunFile &&
                                        (!hooks.canRunFile || hooks.canRunFile(fullEntryPath.as_ref()));
                    if (e.isDir) {
                        if (rMenu.Item("Open Folder", {.icon = Icon::Folder()})) {
                            pendingCmd = PaneMenuCmd::ActivateRow;
                            pendingRowIdx = rIdx;
                        }
                    } else {
                        if (isInspect) {
                            if (rMenu.Item("Inspect Data / Media (Enter)", {.icon = Icon::Eye()})) {
                                pendingCmd = PaneMenuCmd::InspectRow;
                                pendingRowIdx = rIdx;
                            }
                        }
                        if (canRun) {
                            const keel::StringRef runLbl = hooks.runActionLabel
                                ? hooks.runActionLabel(fullEntryPath.as_ref())
                                : keel::StringRef("Run (F9)");
                            if (rMenu.Item(runLbl, {.icon = Icon::Play()})) {
                                pendingCmd = PaneMenuCmd::RunRow;
                                pendingRowIdx = rIdx;
                            }
                        }
                        if (rMenu.Item("View (F3)", {.icon = Icon::Eye()})) {
                            pendingCmd = PaneMenuCmd::ViewRow;
                            pendingRowIdx = rIdx;
                        }
                        if (rMenu.Item("Edit (F4)", {.icon = Icon::Edit()})) {
                            pendingCmd = PaneMenuCmd::EditRow;
                            pendingRowIdx = rIdx;
                        }
                        if (hooks.onOpenInIde) {
                            if (rMenu.Item("Open in IDE", {.icon = Icon::ExternalLink()})) {
                                pendingCmd = PaneMenuCmd::OpenInIdeRow;
                                pendingRowIdx = rIdx;
                            }
                        }
                    }
                    rMenu.Separator();
                    if (rMenu.Item(isMarked ? "Unmark Item (Space/Ins)" : "Mark Item (Space/Ins)")) {
                        pendingCmd = PaneMenuCmd::ToggleMarkRow;
                        pendingRowIdx = rIdx;
                    }
                    if (rMenu.Item("Select by Mask... (+)")) {
                        pendingCmd = PaneMenuCmd::SelectByMask;
                    }
                    if (rMenu.Item("Invert Selection (*)")) {
                        pendingCmd = PaneMenuCmd::InvertMarks;
                    }
                    if (!pane.markedNames.empty()) {
                        if (rMenu.Item("Clear Selection")) {
                            pendingCmd = PaneMenuCmd::ClearMarks;
                        }
                    }
                    rMenu.Separator();
                    if (rMenu.Item("Copy... (F5)", {.icon = Icon::Copy()})) {
                        pendingCmd = PaneMenuCmd::CopyRow;
                        pendingRowIdx = rIdx;
                    }
                    if (rMenu.Item("Rename / Move... (F6)")) {
                        pendingCmd = PaneMenuCmd::RenMovRow;
                        pendingRowIdx = rIdx;
                    }
                    if (rMenu.Item("Copy Path")) {
                        pendingCmd = PaneMenuCmd::CopyText;
                        pendingText = fullEntryPath.clone();
                    }
                    if (rMenu.Item("Copy Name")) {
                        pendingCmd = PaneMenuCmd::CopyText;
                        pendingText = keel::String::from(e.name.as_ref());
                    }
                    if (hooks.onPinShortcut) {
                        if (rMenu.Item("Pin to Shortcuts", {.icon = Icon::Flash()})) {
                            pendingCmd = PaneMenuCmd::PinRow;
                            pendingRowIdx = rIdx;
                        }
                    }
                    rMenu.Separator();
                    if (rMenu.Item("New File... (Shift+F4)", {.icon = Icon::Plus()})) {
                        pendingCmd = PaneMenuCmd::NewFile;
                    }
                    if (rMenu.Item("New Folder... (F7)", {.icon = Icon::Folder()})) {
                        pendingCmd = PaneMenuCmd::NewFolder;
                    }
                    rMenu.Separator();
                    if (rMenu.Item("Delete (F8)", {.icon = Icon::Trash(), .variant = UiVariant::Danger})) {
                        pendingCmd = PaneMenuCmd::DeleteRow;
                        pendingRowIdx = rIdx;
                    }
                    rMenu.Separator();
                    emitViewSubmenus(rMenu);
                }
            }
            if (tbl.DoubleClickedRow() >= 0) {
                pendingCmd = PaneMenuCmd::ActivateRow;
                pendingRowIdx = keel::as<keel::usize>(tbl.DoubleClickedRow());
            }
        }

        const keel::f32 hdrH = (kTableHeaderH < tblRect.h) ? kTableHeaderH : tblRect.h;
        const Rect hdrRect{tblRect.x, tblRect.y, tblRect.w, hdrH};
        Response hdrRes{};
        hdrRes.rect = hdrRect;
        hdrRes.rightClicked = !rowRightClicked &&
                              hdrRect.w > 1.0f &&
                              hdrRect.h > 1.0f &&
                              ui.IsRectHovered(tblId, hdrRect) &&
                              ui.IsRightMouseClicked();
        if (hdrRes.rightClicked) {
            m_activePane = paneIdx;
        }
        {
            auto hdrMenuScope = ui.IdScope("cmd_hdr_menu");
            keel::discard(hdrMenuScope);
            if (auto hdrMenu = ContextMenuOnRightClick(ui, hdrRes, {.size = UiSize::Sm})) {
                emitColumnsItems(hdrMenu);
                hdrMenu.Separator();
                if (auto sortSub = hdrMenu.SubMenu("Sort By")) {
                    emitSortItems(sortSub);
                }
                hdrMenu.Separator();
                if (hdrMenu.Item("Reset Default Columns")) {
                    resetPaneColumnsToDefault();
                }
            }
        }

        const Rect bodyRect{
            tblRect.x,
            tblRect.y + hdrH,
            tblRect.w,
            (tblRect.h > hdrH) ? (tblRect.h - hdrH) : 0.0f
        };
        Response bodyRes{};
        bodyRes.rect = bodyRect;
        bodyRes.rightClicked = !rowRightClicked &&
                               !hdrRes.rightClicked &&
                               bodyRect.w > 1.0f &&
                               bodyRect.h > 1.0f &&
                               ui.IsRectHovered(tblId, bodyRect) &&
                               ui.IsRightMouseClicked();
        if (bodyRes.rightClicked) {
            m_activePane = paneIdx;
        }
        {
            auto bgMenuScope = ui.IdScope("cmd_bg_menu");
            keel::discard(bgMenuScope);
            if (auto bgMenu = ContextMenuOnRightClick(ui, bodyRes, {.size = UiSize::Sm})) {
                if (bgMenu.Item("New File... (Shift+F4)", {.icon = Icon::Plus()})) {
                    pendingCmd = PaneMenuCmd::NewFile;
                }
                if (bgMenu.Item("New Folder... (F7)", {.icon = Icon::Folder()})) {
                    pendingCmd = PaneMenuCmd::NewFolder;
                }
                if (bgMenu.Item("Refresh (Ctrl+R)", {.icon = Icon::Refresh()})) {
                    pendingCmd = PaneMenuCmd::Refresh;
                }
                bgMenu.Separator();
                if (bgMenu.Item("Copy Folder Path", {.icon = Icon::Copy()})) {
                    pendingCmd = PaneMenuCmd::CopyText;
                    pendingText = pane.path.clone();
                }
                bgMenu.Separator();
                if (bgMenu.Item("Select by Mask... (+)")) {
                    pendingCmd = PaneMenuCmd::SelectByMask;
                }
                if (bgMenu.Item("Deselect by Mask... (-)")) {
                    pendingCmd = PaneMenuCmd::DeselectByMask;
                }
                if (bgMenu.Item("Invert Selection (*)")) {
                    pendingCmd = PaneMenuCmd::InvertMarks;
                }
                if (!pane.markedNames.empty()) {
                    if (bgMenu.Item("Clear Selection")) {
                        pendingCmd = PaneMenuCmd::ClearMarks;
                    }
                }
                bgMenu.Separator();
                emitViewSubmenus(bgMenu);
            }
        }

        if (needRebuildView) {
            RebuildPaneView(paneIdx);
            if (hooks.onSaveUiConfig) hooks.onSaveUiConfig();
        }

        switch (pendingCmd) {
            case PaneMenuCmd::ActivateRow:
                ActivateRow(paneIdx, pendingRowIdx, hooks);
                break;
            case PaneMenuCmd::InspectRow:
                m_activePane = paneIdx;
                pane.tableState.selectedRow = keel::as<keel::i32>(pendingRowIdx);
                if (const CommanderDirEntry* selE = SelectedEntry(paneIdx)) {
                    if (!selE->isDir) {
                        OpenInspector(m_vfs->JoinPath(pane.path.as_ref(), selE->name.as_ref()).as_ref());
                    }
                }
                break;
            case PaneMenuCmd::RunRow:
                m_activePane = paneIdx;
                pane.tableState.selectedRow = keel::as<keel::i32>(pendingRowIdx);
                TriggerRunSelected(hooks);
                break;
            case PaneMenuCmd::OpenInIdeRow:
                m_activePane = paneIdx;
                pane.tableState.selectedRow = keel::as<keel::i32>(pendingRowIdx);
                if (const CommanderDirEntry* selE = SelectedEntry(paneIdx)) {
                    if (!selE->isDir && hooks.onOpenInIde) {
                        hooks.onOpenInIde(
                            m_vfs->JoinPath(pane.path.as_ref(), selE->name.as_ref()).as_ref(),
                            1u,
                            1u
                        );
                    }
                }
                break;
            case PaneMenuCmd::GoParent:
                m_activePane = paneIdx;
                NavigateUp(paneIdx);
                break;
            case PaneMenuCmd::ViewRow:
                m_activePane = paneIdx;
                pane.tableState.selectedRow = keel::as<keel::i32>(pendingRowIdx);
                TriggerView(hooks);
                break;
            case PaneMenuCmd::EditRow:
                m_activePane = paneIdx;
                pane.tableState.selectedRow = keel::as<keel::i32>(pendingRowIdx);
                TriggerEdit(hooks);
                break;
            case PaneMenuCmd::CopyRow:
                m_activePane = paneIdx;
                pane.tableState.selectedRow = keel::as<keel::i32>(pendingRowIdx);
                TriggerCopy(hooks);
                break;
            case PaneMenuCmd::RenMovRow:
                m_activePane = paneIdx;
                pane.tableState.selectedRow = keel::as<keel::i32>(pendingRowIdx);
                TriggerRenMov(hooks);
                break;
            case PaneMenuCmd::DeleteRow:
                m_activePane = paneIdx;
                pane.tableState.selectedRow = keel::as<keel::i32>(pendingRowIdx);
                TriggerDelete(hooks);
                break;
            case PaneMenuCmd::PinRow:
                m_activePane = paneIdx;
                pane.tableState.selectedRow = keel::as<keel::i32>(pendingRowIdx);
                TriggerPin(hooks);
                break;
            case PaneMenuCmd::ToggleMarkRow:
                m_activePane = paneIdx;
                if (pendingRowIdx >= parentOffset && (pendingRowIdx - parentOffset) < pane.entries.size()) {
                    ToggleMarkEntry(paneIdx, pane.entries[pendingRowIdx - parentOffset].name.as_ref());
                }
                break;
            case PaneMenuCmd::SelectByMask:
                m_activePane = paneIdx;
                m_opsModals.OpenSelectMask(true);
                break;
            case PaneMenuCmd::DeselectByMask:
                m_activePane = paneIdx;
                m_opsModals.OpenSelectMask(false);
                break;
            case PaneMenuCmd::InvertMarks:
                m_activePane = paneIdx;
                InvertSelection(paneIdx);
                break;
            case PaneMenuCmd::ClearMarks:
                m_activePane = paneIdx;
                ClearSelection(paneIdx);
                break;
            case PaneMenuCmd::NewFile:
                m_activePane = paneIdx;
                TriggerNewFile();
                break;
            case PaneMenuCmd::NewFolder:
                m_activePane = paneIdx;
                TriggerMkdir();
                break;
            case PaneMenuCmd::Refresh:
                ReloadPane(paneIdx);
                break;
            case PaneMenuCmd::CopyText:
                ui.SetClipboardText(pendingText.as_ref());
                if (hooks.onStatus) hooks.onStatus("Copied to clipboard", false);
                break;
            case PaneMenuCmd::None:
            default:
                break;
        }

        if (auto sb = StatusBar(ui, StatusBarOptions{
            .showResizeGrip = false,
            .size = UiSize::Sm,
        })) {
            char szBuf[40]{};
            keel::StringRef selText = pane.path.as_ref();
            const keel::usize markCnt = MarkedCount(paneIdx);
            if (markCnt > 0u) {
                selText = ui.Format(
                    "Selected: {} {} ({})",
                    markCnt,
                    markCnt == 1u ? "item" : "items",
                    FormatBytesCompact(MarkedBytes(paneIdx), szBuf, sizeof(szBuf))
                );
            } else if (pane.tableState.selectedRows.size() >= 2u) {
                keel::Array<CommanderBatchItem> tmpSel{};
                CollectEffectiveBatchItems(paneIdx, tmpSel);
                keel::u64 multiBytes = 0u;
                for (keel::usize bi = 0u; bi < tmpSel.size(); ++bi) {
                    if (!tmpSel[bi].isDir) multiBytes += tmpSel[bi].byteSize;
                }
                selText = ui.Format(
                    "Selected: {} items ({})",
                    tmpSel.size(),
                    FormatBytesCompact(multiBytes, szBuf, sizeof(szBuf))
                );
            } else if (IsParentRowSelected(paneIdx)) {
                selText = "..  <Parent directory>";
            } else if (const CommanderDirEntry* selEntry = SelectedEntry(paneIdx)) {
                selText = selEntry->isDir
                    ? ui.Format("{}  <DIR>", selEntry->name.as_ref())
                    : ui.Format("{}  ({})", selEntry->name.as_ref(), FormatBytesCompact(selEntry->size, szBuf, sizeof(szBuf)));
            }
            sb.Segment(StatusItemOptions{
                .text = selText,
                .dotColor = markCnt > 0u
                    ? ui.GetTheme().GetSemanticAccent(UiVariant::Warning)
                    : (isActive ? ui.GetTheme().palette.accent : Color::Transparent()),
                .priority = 2,
            });
            sb.Spacer();
            char totBuf[40]{};
            sb.Segment(StatusItemOptions{
                .text = ui.Format(
                    "{} dirs, {} files ({})",
                    pane.dirCount,
                    pane.fileCount,
                    FormatBytesCompact(pane.totalFileBytes, totBuf, sizeof(totBuf))
                ),
                .priority = 1,
            });
        }
    };

    auto renderQuickViewPane = [&]() {
        auto qcol = Column(ui, ColumnOptions{
            .gap = 0.0f,
            .padding = Padding::All(0.0f),
            .width = SizeMode::Stretch,
            .height = SizeMode::Stretch,
        });
        keel::discard(qcol);
        if (auto tb = Toolbar(ui, ToolbarOptions{
            .style = ToolbarStyle::Header,
            .overflow = ToolbarOverflow::AutoCompact,
            .padding = Padding::Symmetric(8.0f, 4.0f),
            .size = UiSize::Sm,
        })) {
            Tag(ui, "QUICK VIEW", TagOptions{.size = UiSize::Sm, .variant = UiVariant::Info});
            Text(ui, m_quickViewPath.as_ref(), TextOptions{.role = TextRole::CodeSmall});
            tb.Spacer();
            if (tb.Action(ToolButtonOptions{.icon = Icon::Close(), .square = true, .tooltip = "Close Quick View (Ctrl+Q)"}).clicked) {
                SetQuickView(false);
            }
        }
        TextAreaOptions qopts{};
        qopts.readOnly = true;
        qopts.showLineNumbers = true;
        qopts.wordWrap = false;
        qopts.syntax = SyntaxForFilePath(m_quickViewPath.as_ref());
        qopts.height = SizeMode::Stretch;
        qopts.border = Border{.width = 0.0f, .radius = 0.0f};
        TextArea(ui, keel::StringRef(m_quickViewText.as_ref()), qopts);
    };

    {
        auto split = SplitView(ui, m_splitRatio, SplitViewOptions{
            .orientation = Orientation::Horizontal,
            .defaultRatio = 0.5f,
            .sashSize = 5.0f,
            .width = SizeMode::Stretch,
            .height = SizeMode::Stretch,
        });
        {
            auto p0 = split.First();
            keel::discard(p0);
            if (m_quickView && m_activePane == 1u) renderQuickViewPane();
            else renderPane(0u);
        }
        {
            auto p1 = split.Second();
            keel::discard(p1);
            if (m_quickView && m_activePane == 0u) renderQuickViewPane();
            else renderPane(1u);
        }
    }

    Separator(ui);

    // Bottom Dual-Pane Function Key Bar (F3..F9)
    {
        auto kb = Row(ui, RowOptions{
            .gap = 6.0f,
            .padding = Padding::Symmetric(6.0f, 5.0f),
            .align = Alignment::Center,
            .width = SizeMode::Stretch,
            .height = AxisSize::Fit(),
        });
        keel::discard(kb);
        const CommanderDirEntry* sel = SelectedEntry(m_activePane);
        const bool hasSel = (sel != nullptr) || (MarkedCount(m_activePane) > 0u);
        const bool hasFileSel = (sel != nullptr && !sel->isDir);
        const keel::String selFull = hasFileSel
            ? m_vfs->JoinPath(m_panes[m_activePane].path.as_ref(), sel->name.as_ref())
            : keel::String{};
        const bool canRunSel = hasFileSel && hooks.onRunFile &&
            (!hooks.canRunFile || hooks.canRunFile(selFull.as_ref()));

        if (Button(ui, ButtonOptions{.text = "View", .badge = "F3", .focusable = false, .tooltip = "Open file in Inspector / Viewer (F3)", .disabled = !hasSel, .size = UiSize::Sm, .width = SizeMode::Stretch, .style = ButtonStyle::Soft}).clicked) {
            TriggerView(hooks);
        }
        if (Button(ui, ButtonOptions{.text = "Edit", .badge = "F4", .focusable = false, .tooltip = "Open file in Modal Editor (F4)", .disabled = !hasFileSel, .size = UiSize::Sm, .width = SizeMode::Stretch, .style = ButtonStyle::Soft}).clicked) {
            TriggerEdit(hooks);
        }
        if (Button(ui, ButtonOptions{.text = "Quick", .badge = "^Q", .active = m_quickView, .focusable = false, .tooltip = "Toggle Quick View in opposite pane (Ctrl+Q)", .size = UiSize::Sm, .width = SizeMode::Stretch, .style = ButtonStyle::Soft}).clicked) {
            SetQuickView(!m_quickView);
        }
        if (Button(ui, ButtonOptions{.text = "Copy", .badge = "F5", .focusable = false, .tooltip = "Copy asynchronously to target path (F5)", .disabled = !hasSel, .size = UiSize::Sm, .width = SizeMode::Stretch, .style = ButtonStyle::Soft}).clicked) {
            TriggerCopy(hooks);
        }
        if (Button(ui, ButtonOptions{.text = "RenMov", .badge = "F6", .focusable = false, .tooltip = "Rename or move item (F6)", .disabled = !hasSel, .size = UiSize::Sm, .width = SizeMode::Stretch, .style = ButtonStyle::Soft}).clicked) {
            TriggerRenMov(hooks);
        }
        if (Button(ui, ButtonOptions{.text = "Mkdir", .badge = "F7", .focusable = false, .tooltip = "Create directory (F7)", .size = UiSize::Sm, .width = SizeMode::Stretch, .style = ButtonStyle::Soft}).clicked) {
            TriggerMkdir();
        }
        if (Button(ui, ButtonOptions{.text = "Delete", .badge = "F8", .focusable = false, .tooltip = "Delete selected item (F8)", .disabled = !hasSel, .size = UiSize::Sm, .width = SizeMode::Stretch, .style = ButtonStyle::Soft, .variant = UiVariant::Danger}).clicked) {
            TriggerDelete(hooks);
        }
        if (hooks.onRunFile) {
            if (Button(ui, ButtonOptions{.text = "Run", .badge = "F9", .focusable = false, .tooltip = "Run selected script / app (F9)", .disabled = !canRunSel, .size = UiSize::Sm, .width = SizeMode::Stretch, .style = ButtonStyle::Soft, .variant = UiVariant::Info}).clicked) {
                TriggerRunSelected(hooks);
            }
        }
        if (Button(ui, ButtonOptions{.text = "New", .badge = "+F4", .focusable = false, .tooltip = "Create & edit new text/script file (Shift+F4)", .size = UiSize::Sm, .width = SizeMode::Stretch, .style = ButtonStyle::Soft}).clicked) {
            TriggerNewFile();
        }
        if (m_cfg.showPinButton || hooks.onPinShortcut) {
            if (Button(ui, ButtonOptions{.text = "Pin", .icon = Icon::Flash(), .focusable = false, .tooltip = "Pin selected item to Shortcuts", .disabled = !hasSel || !hooks.onPinShortcut, .size = UiSize::Sm, .style = ButtonStyle::Ghost}).clicked) {
                TriggerPin(hooks);
            }
        }
    }
}

void CommanderWorkbench::RenderOverlayModals(
    guikit::Context& ui,
    bool externalModalOnTop,
    const CommanderHostHooks& hooks
) {
    if (m_inspectSource.Pump()) {
        ui.InvalidateAll();
    }
    m_editorModal.Render(ui, *m_vfs, externalModalOnTop || m_inspectorModal.IsOpen(), FileEditorModalCallbacks{
        .onStatus = [&](keel::StringRef s, bool err) {
            if (hooks.onStatus) hooks.onStatus(s, err);
        },
        .onFileSaved = [&](keel::StringRef savedDir, keel::StringRef savedName) {
            for (keel::usize p = 0u; p < 2u; ++p) {
                if (m_panes[p].path.as_ref() == savedDir) {
                    ReloadPane(p, savedName);
                }
            }
        },
        .canRunFile = hooks.canRunFile
            ? keel::Function<bool(keel::StringRef)>([&](keel::StringRef p) { return hooks.canRunFile(p); })
            : keel::Function<bool(keel::StringRef)>{},
        .onRunFile = hooks.onRunFile
            ? keel::Function<void(keel::StringRef)>([&](keel::StringRef p) {
                  hooks.onRunFile(p, m_vfs->ParentPath(p).as_ref());
              })
            : keel::Function<void(keel::StringRef)>{},
        .onOpenInIde = hooks.onOpenInIde
            ? keel::Function<void(keel::StringRef, keel::usize, keel::usize)>(
                  [&](keel::StringRef p, keel::usize l, keel::usize c) { hooks.onOpenInIde(p, l, c); }
              )
            : keel::Function<void(keel::StringRef, keel::usize, keel::usize)>{},
    });

    m_inspectorModal.Render(
        ui,
        m_inspectSource,
        hooks.inspectorHostActions,
        hooks.onInspectorHostAction
            ? keel::Function<void(const guikit::inspector::InspectActionContext&)>(
                  [&](const guikit::inspector::InspectActionContext& ctx) { hooks.onInspectorHostAction(ctx); }
              )
            : keel::Function<void(const guikit::inspector::InspectActionContext&)>{}
    );
}

void CommanderWorkbench::Render(
    guikit::Context& ui,
    bool externalModalOpen,
    const CommanderHostHooks& hooks
) {
    if (m_inspectSource.Pump()) {
        ui.InvalidateAll();
    }
    if (m_panes[0].needsReload) ReloadPane(0u);
    if (m_panes[1].needsReload) ReloadPane(1u);

    HandleShortcuts(ui, externalModalOpen, hooks);
    RenderPanels(ui, hooks);

    const keel::usize oppPane = 1u - m_activePane;
    m_opsModals.Render(
        ui,
        *m_vfs,
        m_panes[m_activePane].path.as_ref(),
        m_panes[oppPane].path.as_ref(),
        m_panes[0].path.as_ref(),
        m_panes[1].path.as_ref(),
        CommanderOpsCallbacks{
            .onStatus = [&](keel::StringRef s, bool err) {
                if (hooks.onStatus) hooks.onStatus(s, err);
            },
            .onReloadPanes = [&](keel::StringRef selLeft, keel::StringRef selRight) {
                ReloadPane(0u, selLeft);
                ReloadPane(1u, selRight);
            },
            .onCreateAndEditFile = [&](keel::StringRef path) {
                keel::discard(OpenEditor(path, true, hooks.onStatus));
            },
            .onBatchJobCompleted = [&]() {
                ClearSelection(0u);
                ClearSelection(1u);
            },
            .onApplyMask = [&](keel::StringRef maskPat, bool selectMatches) {
                const keel::usize n = SelectByMask(m_activePane, maskPat, selectMatches);
                if (hooks.onStatus) {
                    hooks.onStatus(
                        keel::format(
                            "{} {} item(s) matching '{}'",
                            selectMatches ? "Selected" : "Deselected",
                            n,
                            maskPat
                        ).as_ref(),
                        false
                    );
                }
            },
        }
    );

    if (!m_deferOverlayModals) {
        RenderOverlayModals(ui, externalModalOpen, hooks);
    }
}

} // namespace cmdeck::commander
