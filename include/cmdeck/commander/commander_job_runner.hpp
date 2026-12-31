#pragma once

#include "cmdeck/commander/commander_vfs.hpp"
#include "keel/array.h"
#include "keel/core.h"
#include "keel/ref.h"
#include "keel/smart_ptr.h"
#include "keel/string.h"

namespace cmdeck::commander {

enum class CommanderJobKind : keel::u8 {
    None = 0u,
    Copy,
    Move,
    Delete
};

enum class CommanderJobState : keel::u8 {
    Idle = 0u,
    Running,
    PausedConflict,
    Succeeded,
    Failed,
    Cancelled
};

enum class CommanderConflictChoice : keel::u8 {
    Overwrite = 0u,
    Skip,
    OverwriteAll,
    SkipAll,
    Abort
};

struct CommanderBatchItem {
    keel::String name{};
    keel::String fullPath{};
    bool isDir = false;
    keel::u64 byteSize = 0u;

    [[nodiscard]] CommanderBatchItem Clone() const {
        CommanderBatchItem c{};
        c.name = name.clone();
        c.fullPath = fullPath.clone();
        c.isDir = isDir;
        c.byteSize = byteSize;
        return c;
    }
};

struct CommanderJobSnapshot {
    CommanderJobKind kind = CommanderJobKind::None;
    CommanderJobState state = CommanderJobState::Idle;
    keel::String currentItem{};
    keel::String conflictPath{};
    keel::String errorMsg{};
    keel::String resultTargetName{};
    keel::String resultTargetDir{};
    keel::u64 filesDone = 0u;
    keel::u64 filesTotal = 0u;
    keel::u64 bytesDone = 0u;
    keel::u64 bytesTotal = 0u;
    keel::f64 throughputBytesPerSec = 0.0;

    [[nodiscard]] bool IsActive() const noexcept {
        return state == CommanderJobState::Running || state == CommanderJobState::PausedConflict;
    }
    [[nodiscard]] bool IsFinished() const noexcept {
        return state == CommanderJobState::Succeeded ||
               state == CommanderJobState::Failed ||
               state == CommanderJobState::Cancelled;
    }
};

/// Non-blocking background worker executing recursive `Copy`, `Move`, and `Delete` jobs
/// with byte-accurate progress, throughput telemetry, `Cancel`, and conflict resolution.
class CommanderJobRunner {
public:
    explicit CommanderJobRunner(bool useAsyncThread = true);
    ~CommanderJobRunner() noexcept;

    CommanderJobRunner(const CommanderJobRunner&) = delete;
    CommanderJobRunner& operator=(const CommanderJobRunner&) = delete;

    bool StartCopy(ICommanderVfs& vfs, keel::StringRef srcPath, bool isDir, keel::StringRef dstPath);
    bool StartMove(ICommanderVfs& vfs, keel::StringRef srcPath, bool isDir, keel::StringRef dstPath);
    bool StartDelete(ICommanderVfs& vfs, keel::StringRef targetPath, bool isDir);

    bool StartBatchCopy(ICommanderVfs& vfs, keel::ArrayRef<CommanderBatchItem> items, keel::StringRef dstDir);
    bool StartBatchMove(ICommanderVfs& vfs, keel::ArrayRef<CommanderBatchItem> items, keel::StringRef dstDir);
    bool StartBatchDelete(ICommanderVfs& vfs, keel::ArrayRef<CommanderBatchItem> items);

    void ResolveConflict(CommanderConflictChoice choice) noexcept;
    void RequestCancel() noexcept;

    [[nodiscard]] CommanderJobSnapshot Snapshot() const;

    /// Acknowledges and clears a finished (`Succeeded / Failed / Cancelled`) job state.
    void DismissFinished() noexcept;

private:
    struct Impl;
    keel::UniquePtr<Impl> m_impl{};
};

} // namespace cmdeck::commander
