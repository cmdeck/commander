#pragma once

#include "cmdeck/commander/commander_job_runner.hpp"
#include "cmdeck/commander/commander_vfs.hpp"
#include "guikit/context.hpp"
#include "keel/core.h"
#include "keel/function.h"
#include "keel/string.h"

namespace cmdeck::commander {

struct CommanderOpsCallbacks {
    keel::Function<void(keel::StringRef msg, bool isError)> onStatus{};
    keel::Function<void(keel::StringRef selectLeft, keel::StringRef selectRight)> onReloadPanes{};
    keel::Function<void(keel::StringRef path)> onCreateAndEditFile{};
    keel::Function<void()> onBatchJobCompleted{};
    keel::Function<void(keel::StringRef maskPattern, bool selectMatches)> onApplyMask{};
};

class CommanderOpsModals {
public:
    explicit CommanderOpsModals(bool asyncJobs = true) : m_jobRunner(asyncJobs) {}

    void OpenCopy(keel::StringRef srcName, keel::StringRef srcPath, bool isDir, keel::StringRef dstDefault);
    void OpenBatchCopy(keel::ArrayRef<CommanderBatchItem> items, keel::StringRef dstDirDefault);
    void OpenRenMov(keel::StringRef srcName, keel::StringRef oldPath, bool isDir, keel::StringRef dstDefault);
    void OpenBatchMove(keel::ArrayRef<CommanderBatchItem> items, keel::StringRef dstDirDefault);
    void OpenMkdir();
    void OpenNewFile(keel::StringRef defaultName = "script.m");
    void OpenDelete(keel::StringRef targetName, keel::StringRef targetPath, bool isDir);
    void OpenBatchDelete(keel::ArrayRef<CommanderBatchItem> items);
    void OpenSelectMask(bool selectMatches = true, keel::StringRef defaultMask = "*.*");

    [[nodiscard]] bool IsAnyOpen() const noexcept;
    [[nodiscard]] CommanderJobRunner& JobRunner() noexcept { return m_jobRunner; }
    [[nodiscard]] const CommanderJobRunner& JobRunner() const noexcept { return m_jobRunner; }

    void Render(
        guikit::Context& ui,
        ICommanderVfs& vfs,
        keel::StringRef activePanePath,
        keel::StringRef oppositePanePath,
        keel::StringRef leftPanePath,
        keel::StringRef rightPanePath,
        const CommanderOpsCallbacks& cbs
    );

private:
    CommanderJobRunner m_jobRunner;

    bool m_copyOpen = false;
    keel::String m_copySrcPath{};
    keel::String m_copySrcName{};
    bool m_copyIsDir = false;
    keel::String m_copyDstInput{};

    bool m_mkdirOpen = false;
    keel::String m_mkdirNameInput{};

    bool m_newFileOpen = false;
    keel::String m_newFileNameInput{};

    bool m_renameOpen = false;
    keel::String m_renameOldPath{};
    keel::String m_renameSrcName{};
    bool m_renameIsDir = false;
    keel::String m_renameNewInput{};

    bool m_deleteOpen = false;
    keel::String m_deleteTargetPath{};
    keel::String m_deleteTargetName{};
    bool m_deleteIsDir = false;

    keel::Array<CommanderBatchItem> m_batchItems{};
    bool m_isBatchOp = false;

    bool m_maskOpen = false;
    bool m_maskSelectMode = true;
    keel::String m_maskInput{"*.*"};
};

} // namespace cmdeck::commander
