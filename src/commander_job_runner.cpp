#include "cmdeck/commander/commander_job_runner.hpp"

#include "keel/array.h"
#include "keel/atomic.h"
#include "keel/format.h"
#include "keel/fs.h"
#include "keel/sync.h"
#include "keel/thread.h"
#include "keel/time.h"

namespace cmdeck::commander {

namespace {

struct ManifestItem {
    keel::String srcPath{};
    keel::String dstPath{};
    bool isDir = false;
    keel::u64 byteSize = 0u;
};

bool IsSubPathCheck(keel::StringRef parentDir, keel::StringRef candidate) noexcept {
    if (candidate.size() < parentDir.size()) {
        return false;
    }
    if (CompareAsciiCaseInsensitive(candidate.substr(0u, parentDir.size()), parentDir) != 0) {
        return false;
    }
    if (candidate.size() == parentDir.size()) {
        return true;
    }
    const char lastParent = parentDir.empty() ? '\0' : parentDir[parentDir.size() - 1u];
    if (lastParent == '/' || lastParent == '\\') {
        return true;
    }
    const char sep = candidate[parentDir.size()];
    return sep == '/' || sep == '\\';
}

keel::Error BuildCopyManifestRecursive(
    ICommanderVfs& vfs,
    keel::StringRef srcPath,
    keel::StringRef dstPath,
    bool isDir,
    keel::Array<ManifestItem>& outPreOrder,
    keel::u64& ioTotalFiles,
    keel::u64& ioTotalBytes,
    keel::usize depth = 0u
) {
    if (depth > 64u) {
        return keel::Error{keel::ErrorCode::Overflow, 0};
    }
    if (!isDir) {
        keel::Array<CommanderDirEntry> parentList{};
        const keel::String parentDir = vfs.ParentPath(srcPath);
        const keel::StringRef base = keel::path_basename(srcPath);
        keel::u64 sz = 0u;
        if (vfs.ListDir(parentDir.as_ref(), parentList).is_ok()) {
            for (keel::usize i = 0u; i < parentList.size(); ++i) {
                if (parentList[i].name.as_ref() == base) {
                    sz = parentList[i].size;
                    break;
                }
            }
        }
        ManifestItem item{};
        item.srcPath = keel::String::from(srcPath);
        item.dstPath = keel::String::from(dstPath);
        item.isDir = false;
        item.byteSize = sz;
        outPreOrder.push_back(keel::move(item));
        ++ioTotalFiles;
        ioTotalBytes += sz;
        return keel::Error::ok();
    }

    if (IsSubPathCheck(srcPath, dstPath)) {
        return keel::Error{keel::ErrorCode::InvalidArgument, 0};
    }

    ManifestItem dirItem{};
    dirItem.srcPath = keel::String::from(srcPath);
    dirItem.dstPath = keel::String::from(dstPath);
    dirItem.isDir = true;
    outPreOrder.push_back(keel::move(dirItem));

    keel::Array<CommanderDirEntry> children{};
    const keel::Error le = vfs.ListDir(srcPath, children);
    if (le.is_err()) {
        return le;
    }
    for (keel::usize i = 0u; i < children.size(); ++i) {
        const keel::String childSrc = vfs.JoinPath(srcPath, children[i].name.as_ref());
        const keel::String childDst = vfs.JoinPath(dstPath, children[i].name.as_ref());
        const keel::Error ce = BuildCopyManifestRecursive(
            vfs,
            childSrc.as_ref(),
            childDst.as_ref(),
            children[i].isDir,
            outPreOrder,
            ioTotalFiles,
            ioTotalBytes,
            depth + 1u
        );
        if (ce.is_err()) {
            return ce;
        }
    }
    return keel::Error::ok();
}

keel::Error BuildDeletePostOrderRecursive(
    ICommanderVfs& vfs,
    keel::StringRef targetPath,
    bool isDir,
    keel::Array<ManifestItem>& outPostOrder,
    keel::u64& ioTotalItems,
    keel::usize depth = 0u
) {
    if (depth > 64u) {
        return keel::Error{keel::ErrorCode::Overflow, 0};
    }
    if (isDir) {
        keel::Array<CommanderDirEntry> children{};
        const keel::Error le = vfs.ListDir(targetPath, children);
        if (le.is_err()) {
            return le;
        }
        for (keel::usize i = 0u; i < children.size(); ++i) {
            const keel::String child = vfs.JoinPath(targetPath, children[i].name.as_ref());
            const keel::Error ce = BuildDeletePostOrderRecursive(
                vfs,
                child.as_ref(),
                children[i].isDir,
                outPostOrder,
                ioTotalItems,
                depth + 1u
            );
            if (ce.is_err()) {
                return ce;
            }
        }
    }
    ManifestItem item{};
    item.srcPath = keel::String::from(targetPath);
    item.isDir = isDir;
    outPostOrder.push_back(keel::move(item));
    ++ioTotalItems;
    return keel::Error::ok();
}

} // namespace

struct CommanderJobRunner::Impl {
    bool wantAsync = true;
    mutable keel::Mutex mutex{};
    keel::CondVar conflictCv{};
    keel::Thread worker{};

    keel::Atomic<keel::u32> cancelRequested{0u};
    bool waitingConflict = false;
    CommanderConflictChoice conflictReply = CommanderConflictChoice::Overwrite;
    bool overwriteAll = false;
    bool skipAll = false;

    CommanderJobSnapshot snap{};

    explicit Impl(bool asyncThread) : wantAsync(asyncThread) {}
    ~Impl() noexcept {
        CancelAndJoin();
    }

    void CancelAndJoin() noexcept {
        cancelRequested.store(1u);
        {
            keel::LockGuard lock(mutex);
            if (waitingConflict) {
                conflictReply = CommanderConflictChoice::Abort;
                waitingConflict = false;
            }
        }
        conflictCv.notify_all();
        if (worker.joinable()) {
            worker.join();
        }
    }

    bool CanLaunchNew() {
        {
            keel::LockGuard lock(mutex);
            if (snap.IsActive()) {
                return false;
            }
        }
        if (worker.joinable()) {
            worker.join();
        }
        cancelRequested.store(0u);
        overwriteAll = false;
        skipAll = false;
        waitingConflict = false;
        return true;
    }

    CommanderConflictChoice AskConflict(keel::StringRef dstFile) {
        if (overwriteAll) {
            return CommanderConflictChoice::Overwrite;
        }
        if (skipAll) {
            return CommanderConflictChoice::Skip;
        }
        if (!wantAsync) {
            // In synchronous headless mode without interactive UI loop, overwrite if explicitly testing or return Overwrite
            return CommanderConflictChoice::Overwrite;
        }

        keel::UniqueLock<keel::Mutex> ulock(mutex);
        snap.state = CommanderJobState::PausedConflict;
        snap.conflictPath = keel::String::from(dstFile);
        waitingConflict = true;
        conflictCv.wait(ulock, [this]() noexcept {
            return !waitingConflict || cancelRequested.load() != 0u;
        });
        snap.conflictPath.clear();
        if (cancelRequested.load() != 0u || conflictReply == CommanderConflictChoice::Abort) {
            return CommanderConflictChoice::Abort;
        }
        snap.state = CommanderJobState::Running;
        if (conflictReply == CommanderConflictChoice::OverwriteAll) {
            overwriteAll = true;
            return CommanderConflictChoice::Overwrite;
        }
        if (conflictReply == CommanderConflictChoice::SkipAll) {
            skipAll = true;
            return CommanderConflictChoice::Skip;
        }
        return conflictReply;
    }

    void RunCopyOrMove(
        ICommanderVfs& vfs,
        keel::String srcPath,
        bool isDir,
        keel::String dstPath,
        bool deleteSourceAfter
    ) {
        const keel::u64 startNs = keel::monotonic_ns();
        if (srcPath == dstPath) {
            keel::LockGuard lock(mutex);
            snap.state = CommanderJobState::Succeeded;
            return;
        }

        // Fast atomic rename attempt for Move when destination does not collide with an existing directory
        if (deleteSourceAfter) {
            bool dstIsDir = false;
            const bool dstExists = vfs.PathExists(dstPath.as_ref(), dstIsDir);
            if (!dstExists) {
                if (vfs.RenamePath(srcPath.as_ref(), dstPath.as_ref()).is_ok()) {
                    keel::LockGuard lock(mutex);
                    snap.filesTotal = 1u;
                    snap.filesDone = 1u;
                    snap.state = CommanderJobState::Succeeded;
                    return;
                }
            }
        }

        keel::Array<ManifestItem> manifest{};
        keel::u64 totalFiles = 0u;
        keel::u64 totalBytes = 0u;
        const keel::Error me = BuildCopyManifestRecursive(
            vfs,
            srcPath.as_ref(),
            dstPath.as_ref(),
            isDir,
            manifest,
            totalFiles,
            totalBytes
        );
        if (me.is_err()) {
            keel::LockGuard lock(mutex);
            snap.state = CommanderJobState::Failed;
            snap.errorMsg = (me.code == keel::ErrorCode::InvalidArgument)
                ? keel::String::from("Cannot copy/move a folder into its own subfolder")
                : keel::String::from("Failed to scan source path");
            return;
        }

        {
            keel::LockGuard lock(mutex);
            snap.filesTotal = totalFiles;
            snap.bytesTotal = totalBytes;
        }

        bool anySkipped = false;
        for (keel::usize i = 0u; i < manifest.size(); ++i) {
            if (cancelRequested.load() != 0u) {
                keel::LockGuard lock(mutex);
                snap.state = CommanderJobState::Cancelled;
                return;
            }
            const auto& it = manifest[i];
            {
                keel::LockGuard lock(mutex);
                snap.currentItem = it.srcPath.clone();
            }

            if (it.isDir) {
                const keel::Error de = vfs.MakeDir(it.dstPath.as_ref());
                if (de.is_err()) {
                    keel::LockGuard lock(mutex);
                    snap.state = CommanderJobState::Failed;
                    snap.errorMsg = keel::format("Cannot create directory {}", it.dstPath.as_ref());
                    return;
                }
                continue;
            }

            bool dstExistsDir = false;
            if (vfs.PathExists(it.dstPath.as_ref(), dstExistsDir) && !dstExistsDir) {
                const CommanderConflictChoice choice = AskConflict(it.dstPath.as_ref());
                if (choice == CommanderConflictChoice::Abort) {
                    keel::LockGuard lock(mutex);
                    snap.state = CommanderJobState::Cancelled;
                    return;
                }
                if (choice == CommanderConflictChoice::Skip) {
                    anySkipped = true;
                    keel::LockGuard lock(mutex);
                    ++snap.filesDone;
                    snap.bytesDone += it.byteSize;
                    continue;
                }
            }

            const keel::Error ce = vfs.CopyFileChunked(
                it.srcPath.as_ref(),
                it.dstPath.as_ref(),
                [&](keel::u64 chunkBytes) -> bool {
                    if (cancelRequested.load() != 0u) {
                        return false;
                    }
                    const keel::u64 elapsedNs = keel::monotonic_ns() - startNs;
                    keel::LockGuard lock(mutex);
                    snap.bytesDone += chunkBytes;
                    if (elapsedNs > 1000000ULL) {
                        snap.throughputBytesPerSec =
                            (keel::as<keel::f64>(snap.bytesDone) * 1.0e9) / keel::as<keel::f64>(elapsedNs);
                    }
                    return true;
                }
            );
            if (ce.code == keel::ErrorCode::Cancelled) {
                keel::LockGuard lock(mutex);
                snap.state = CommanderJobState::Cancelled;
                return;
            }
            if (ce.is_err()) {
                keel::LockGuard lock(mutex);
                snap.state = CommanderJobState::Failed;
                snap.errorMsg = keel::format("Failed copying {}", keel::path_basename(it.srcPath.as_ref()));
                return;
            }

            {
                keel::LockGuard lock(mutex);
                ++snap.filesDone;
            }
        }

        // Cross-volume Move cleanup (only when no files were skipped!)
        if (deleteSourceAfter && !anySkipped) {
            for (keel::usize rev = manifest.size(); rev > 0u; --rev) {
                const auto& it = manifest[rev - 1u];
                keel::discard(vfs.RemoveSingle(it.srcPath.as_ref(), it.isDir));
            }
        }

        keel::LockGuard lock(mutex);
        snap.state = CommanderJobState::Succeeded;
    }

    void RunDelete(ICommanderVfs& vfs, keel::String targetPath, bool isDir) {
        keel::Array<ManifestItem> postOrder{};
        keel::u64 totalItems = 0u;
        const keel::Error me = BuildDeletePostOrderRecursive(
            vfs,
            targetPath.as_ref(),
            isDir,
            postOrder,
            totalItems
        );
        if (me.is_err()) {
            keel::LockGuard lock(mutex);
            snap.state = CommanderJobState::Failed;
            snap.errorMsg = keel::String::from("Failed to scan directory for deletion");
            return;
        }
        {
            keel::LockGuard lock(mutex);
            snap.filesTotal = totalItems;
        }

        for (keel::usize i = 0u; i < postOrder.size(); ++i) {
            if (cancelRequested.load() != 0u) {
                keel::LockGuard lock(mutex);
                snap.state = CommanderJobState::Cancelled;
                return;
            }
            {
                keel::LockGuard lock(mutex);
                snap.currentItem = postOrder[i].srcPath.clone();
            }
            const keel::Error re = vfs.RemoveSingle(postOrder[i].srcPath.as_ref(), postOrder[i].isDir);
            if (re.is_err()) {
                keel::LockGuard lock(mutex);
                snap.state = CommanderJobState::Failed;
                snap.errorMsg = keel::format(
                    "Cannot delete {}",
                    keel::path_basename(postOrder[i].srcPath.as_ref())
                );
                return;
            }
            {
                keel::LockGuard lock(mutex);
                ++snap.filesDone;
            }
        }

        keel::LockGuard lock(mutex);
        snap.state = CommanderJobState::Succeeded;
    }

    void RunBatchCopyOrMove(
        ICommanderVfs& vfs,
        keel::Array<CommanderBatchItem> items,
        keel::String dstDir,
        bool deleteSourceAfter
    ) {
        const keel::u64 startNs = keel::monotonic_ns();
        if (items.empty()) {
            keel::LockGuard lock(mutex);
            snap.state = CommanderJobState::Succeeded;
            return;
        }
        bool dstExistsDir = false;
        if (!vfs.PathExists(dstDir.as_ref(), dstExistsDir)) {
            if (vfs.MakeDir(dstDir.as_ref()).is_err()) {
                keel::LockGuard lock(mutex);
                snap.state = CommanderJobState::Failed;
                snap.errorMsg = keel::format("Cannot create destination directory {}", dstDir.as_ref());
                return;
            }
        }

        keel::Array<ManifestItem> manifest{};
        keel::u64 totalFiles = 0u;
        keel::u64 totalBytes = 0u;
        for (keel::usize k = 0u; k < items.size(); ++k) {
            const keel::String dstPath = vfs.JoinPath(dstDir.as_ref(), items[k].name.as_ref());
            if (items[k].fullPath == dstPath) {
                continue;
            }
            const keel::Error me = BuildCopyManifestRecursive(
                vfs,
                items[k].fullPath.as_ref(),
                dstPath.as_ref(),
                items[k].isDir,
                manifest,
                totalFiles,
                totalBytes
            );
            if (me.is_err()) {
                keel::LockGuard lock(mutex);
                snap.state = CommanderJobState::Failed;
                snap.errorMsg = (me.code == keel::ErrorCode::InvalidArgument)
                    ? keel::String::from("Cannot copy/move a folder into its own subfolder")
                    : keel::format("Failed to scan {}", items[k].name.as_ref());
                return;
            }
        }

        {
            keel::LockGuard lock(mutex);
            snap.filesTotal = totalFiles;
            snap.bytesTotal = totalBytes;
        }

        bool anySkipped = false;
        for (keel::usize i = 0u; i < manifest.size(); ++i) {
            if (cancelRequested.load() != 0u) {
                keel::LockGuard lock(mutex);
                snap.state = CommanderJobState::Cancelled;
                return;
            }
            const auto& it = manifest[i];
            {
                keel::LockGuard lock(mutex);
                snap.currentItem = it.srcPath.clone();
            }

            if (it.isDir) {
                const keel::Error de = vfs.MakeDir(it.dstPath.as_ref());
                if (de.is_err()) {
                    keel::LockGuard lock(mutex);
                    snap.state = CommanderJobState::Failed;
                    snap.errorMsg = keel::format("Cannot create directory {}", it.dstPath.as_ref());
                    return;
                }
                continue;
            }

            bool existsAsDir = false;
            if (vfs.PathExists(it.dstPath.as_ref(), existsAsDir) && !existsAsDir) {
                const CommanderConflictChoice choice = AskConflict(it.dstPath.as_ref());
                if (choice == CommanderConflictChoice::Abort) {
                    keel::LockGuard lock(mutex);
                    snap.state = CommanderJobState::Cancelled;
                    return;
                }
                if (choice == CommanderConflictChoice::Skip) {
                    anySkipped = true;
                    keel::LockGuard lock(mutex);
                    ++snap.filesDone;
                    snap.bytesDone += it.byteSize;
                    continue;
                }
            }

            if (deleteSourceAfter) {
                bool colDir = false;
                if (!vfs.PathExists(it.dstPath.as_ref(), colDir) &&
                    vfs.RenamePath(it.srcPath.as_ref(), it.dstPath.as_ref()).is_ok()) {
                    keel::LockGuard lock(mutex);
                    ++snap.filesDone;
                    snap.bytesDone += it.byteSize;
                    continue;
                }
            }

            const keel::Error ce = vfs.CopyFileChunked(
                it.srcPath.as_ref(),
                it.dstPath.as_ref(),
                [&](keel::u64 chunkBytes) -> bool {
                    if (cancelRequested.load() != 0u) {
                        return false;
                    }
                    const keel::u64 elapsedNs = keel::monotonic_ns() - startNs;
                    keel::LockGuard lock(mutex);
                    snap.bytesDone += chunkBytes;
                    if (elapsedNs > 1000000ULL) {
                        snap.throughputBytesPerSec =
                            (keel::as<keel::f64>(snap.bytesDone) * 1.0e9) / keel::as<keel::f64>(elapsedNs);
                    }
                    return true;
                }
            );
            if (ce.code == keel::ErrorCode::Cancelled) {
                keel::LockGuard lock(mutex);
                snap.state = CommanderJobState::Cancelled;
                return;
            }
            if (ce.is_err()) {
                keel::LockGuard lock(mutex);
                snap.state = CommanderJobState::Failed;
                snap.errorMsg = keel::format("Failed copying {}", keel::path_basename(it.srcPath.as_ref()));
                return;
            }
            {
                keel::LockGuard lock(mutex);
                ++snap.filesDone;
            }
        }

        if (deleteSourceAfter && !anySkipped) {
            for (keel::usize rev = manifest.size(); rev > 0u; --rev) {
                const auto& it = manifest[rev - 1u];
                bool stillExistsDir = false;
                if (vfs.PathExists(it.srcPath.as_ref(), stillExistsDir)) {
                    keel::discard(vfs.RemoveSingle(it.srcPath.as_ref(), it.isDir));
                }
            }
        }

        keel::LockGuard lock(mutex);
        snap.state = CommanderJobState::Succeeded;
    }

    void RunBatchDelete(ICommanderVfs& vfs, keel::Array<CommanderBatchItem> items) {
        keel::Array<ManifestItem> postOrder{};
        keel::u64 totalItems = 0u;
        for (keel::usize k = 0u; k < items.size(); ++k) {
            const keel::Error me = BuildDeletePostOrderRecursive(
                vfs,
                items[k].fullPath.as_ref(),
                items[k].isDir,
                postOrder,
                totalItems
            );
            if (me.is_err()) {
                keel::LockGuard lock(mutex);
                snap.state = CommanderJobState::Failed;
                snap.errorMsg = keel::format("Failed to scan {}", items[k].name.as_ref());
                return;
            }
        }
        {
            keel::LockGuard lock(mutex);
            snap.filesTotal = totalItems;
        }

        for (keel::usize i = 0u; i < postOrder.size(); ++i) {
            if (cancelRequested.load() != 0u) {
                keel::LockGuard lock(mutex);
                snap.state = CommanderJobState::Cancelled;
                return;
            }
            {
                keel::LockGuard lock(mutex);
                snap.currentItem = postOrder[i].srcPath.clone();
            }
            const keel::Error re = vfs.RemoveSingle(postOrder[i].srcPath.as_ref(), postOrder[i].isDir);
            if (re.is_err()) {
                keel::LockGuard lock(mutex);
                snap.state = CommanderJobState::Failed;
                snap.errorMsg = keel::format(
                    "Cannot delete {}",
                    keel::path_basename(postOrder[i].srcPath.as_ref())
                );
                return;
            }
            {
                keel::LockGuard lock(mutex);
                ++snap.filesDone;
            }
        }

        keel::LockGuard lock(mutex);
        snap.state = CommanderJobState::Succeeded;
    }
};

CommanderJobRunner::CommanderJobRunner(bool useAsyncThread)
    : m_impl(keel::make_unique<Impl>(useAsyncThread)) {}

CommanderJobRunner::~CommanderJobRunner() noexcept = default;

bool CommanderJobRunner::StartCopy(
    ICommanderVfs& vfs,
    keel::StringRef srcPath,
    bool isDir,
    keel::StringRef dstPath
) {
    if (!m_impl->CanLaunchNew()) {
        return false;
    }
    {
        keel::LockGuard lock(m_impl->mutex);
        m_impl->snap = CommanderJobSnapshot{};
        m_impl->snap.kind = CommanderJobKind::Copy;
        m_impl->snap.state = CommanderJobState::Running;
        m_impl->snap.currentItem = keel::String::from(srcPath);
        m_impl->snap.resultTargetName = keel::String::from(keel::path_basename(dstPath));
        m_impl->snap.resultTargetDir = vfs.ParentPath(dstPath);
    }

    keel::String s = keel::String::from(srcPath);
    keel::String d = keel::String::from(dstPath);
    if (m_impl->wantAsync) {
        auto th = keel::Thread::spawn([this, &vfs, s = keel::move(s), isDir, d = keel::move(d)]() mutable {
            m_impl->RunCopyOrMove(vfs, keel::move(s), isDir, keel::move(d), false);
        }, "cmdeck_cmd_copy");
        if (th) {
            m_impl->worker = keel::move(th.value());
            return true;
        }
    }
    m_impl->RunCopyOrMove(vfs, keel::String::from(srcPath), isDir, keel::String::from(dstPath), false);
    return true;
}

bool CommanderJobRunner::StartMove(
    ICommanderVfs& vfs,
    keel::StringRef srcPath,
    bool isDir,
    keel::StringRef dstPath
) {
    if (!m_impl->CanLaunchNew()) {
        return false;
    }
    {
        keel::LockGuard lock(m_impl->mutex);
        m_impl->snap = CommanderJobSnapshot{};
        m_impl->snap.kind = CommanderJobKind::Move;
        m_impl->snap.state = CommanderJobState::Running;
        m_impl->snap.currentItem = keel::String::from(srcPath);
        m_impl->snap.resultTargetName = keel::String::from(keel::path_basename(dstPath));
        m_impl->snap.resultTargetDir = vfs.ParentPath(dstPath);
    }

    keel::String s = keel::String::from(srcPath);
    keel::String d = keel::String::from(dstPath);
    if (m_impl->wantAsync) {
        auto th = keel::Thread::spawn([this, &vfs, s = keel::move(s), isDir, d = keel::move(d)]() mutable {
            m_impl->RunCopyOrMove(vfs, keel::move(s), isDir, keel::move(d), true);
        }, "cmdeck_cmd_move");
        if (th) {
            m_impl->worker = keel::move(th.value());
            return true;
        }
    }
    m_impl->RunCopyOrMove(vfs, keel::String::from(srcPath), isDir, keel::String::from(dstPath), true);
    return true;
}

bool CommanderJobRunner::StartDelete(
    ICommanderVfs& vfs,
    keel::StringRef targetPath,
    bool isDir
) {
    if (!m_impl->CanLaunchNew()) {
        return false;
    }
    {
        keel::LockGuard lock(m_impl->mutex);
        m_impl->snap = CommanderJobSnapshot{};
        m_impl->snap.kind = CommanderJobKind::Delete;
        m_impl->snap.state = CommanderJobState::Running;
        m_impl->snap.currentItem = keel::String::from(targetPath);
    }

    keel::String t = keel::String::from(targetPath);
    if (m_impl->wantAsync) {
        auto th = keel::Thread::spawn([this, &vfs, t = keel::move(t), isDir]() mutable {
            m_impl->RunDelete(vfs, keel::move(t), isDir);
        }, "cmdeck_cmd_del");
        if (th) {
            m_impl->worker = keel::move(th.value());
            return true;
        }
    }
    m_impl->RunDelete(vfs, keel::String::from(targetPath), isDir);
    return true;
}

bool CommanderJobRunner::StartBatchCopy(
    ICommanderVfs& vfs,
    keel::ArrayRef<CommanderBatchItem> items,
    keel::StringRef dstDir
) {
    if (items.empty() || !m_impl->CanLaunchNew()) {
        return false;
    }
    keel::Array<CommanderBatchItem> owned{};
    owned.reserve(items.size());
    for (keel::usize i = 0u; i < items.size(); ++i) {
        owned.push_back(items[i].Clone());
    }
    {
        keel::LockGuard lock(m_impl->mutex);
        m_impl->snap = CommanderJobSnapshot{};
        m_impl->snap.kind = CommanderJobKind::Copy;
        m_impl->snap.state = CommanderJobState::Running;
        m_impl->snap.currentItem = owned[0].fullPath.clone();
        m_impl->snap.resultTargetName = owned[0].name.clone();
        m_impl->snap.resultTargetDir = keel::String::from(dstDir);
    }
    keel::String d = keel::String::from(dstDir);
    if (m_impl->wantAsync) {
        auto th = keel::Thread::spawn([this, &vfs, owned = keel::move(owned), d = keel::move(d)]() mutable {
            m_impl->RunBatchCopyOrMove(vfs, keel::move(owned), keel::move(d), false);
        }, "cmdeck_cmd_bcopy");
        if (th) {
            m_impl->worker = keel::move(th.value());
            return true;
        }
    }
    keel::Array<CommanderBatchItem> syncOwned{};
    syncOwned.reserve(items.size());
    for (keel::usize i = 0u; i < items.size(); ++i) syncOwned.push_back(items[i].Clone());
    m_impl->RunBatchCopyOrMove(vfs, keel::move(syncOwned), keel::String::from(dstDir), false);
    return true;
}

bool CommanderJobRunner::StartBatchMove(
    ICommanderVfs& vfs,
    keel::ArrayRef<CommanderBatchItem> items,
    keel::StringRef dstDir
) {
    if (items.empty() || !m_impl->CanLaunchNew()) {
        return false;
    }
    keel::Array<CommanderBatchItem> owned{};
    owned.reserve(items.size());
    for (keel::usize i = 0u; i < items.size(); ++i) {
        owned.push_back(items[i].Clone());
    }
    {
        keel::LockGuard lock(m_impl->mutex);
        m_impl->snap = CommanderJobSnapshot{};
        m_impl->snap.kind = CommanderJobKind::Move;
        m_impl->snap.state = CommanderJobState::Running;
        m_impl->snap.currentItem = owned[0].fullPath.clone();
        m_impl->snap.resultTargetName = owned[0].name.clone();
        m_impl->snap.resultTargetDir = keel::String::from(dstDir);
    }
    keel::String d = keel::String::from(dstDir);
    if (m_impl->wantAsync) {
        auto th = keel::Thread::spawn([this, &vfs, owned = keel::move(owned), d = keel::move(d)]() mutable {
            m_impl->RunBatchCopyOrMove(vfs, keel::move(owned), keel::move(d), true);
        }, "cmdeck_cmd_bmove");
        if (th) {
            m_impl->worker = keel::move(th.value());
            return true;
        }
    }
    keel::Array<CommanderBatchItem> syncOwned{};
    syncOwned.reserve(items.size());
    for (keel::usize i = 0u; i < items.size(); ++i) syncOwned.push_back(items[i].Clone());
    m_impl->RunBatchCopyOrMove(vfs, keel::move(syncOwned), keel::String::from(dstDir), true);
    return true;
}

bool CommanderJobRunner::StartBatchDelete(
    ICommanderVfs& vfs,
    keel::ArrayRef<CommanderBatchItem> items
) {
    if (items.empty() || !m_impl->CanLaunchNew()) {
        return false;
    }
    keel::Array<CommanderBatchItem> owned{};
    owned.reserve(items.size());
    for (keel::usize i = 0u; i < items.size(); ++i) {
        owned.push_back(items[i].Clone());
    }
    {
        keel::LockGuard lock(m_impl->mutex);
        m_impl->snap = CommanderJobSnapshot{};
        m_impl->snap.kind = CommanderJobKind::Delete;
        m_impl->snap.state = CommanderJobState::Running;
        m_impl->snap.currentItem = owned[0].fullPath.clone();
    }
    if (m_impl->wantAsync) {
        auto th = keel::Thread::spawn([this, &vfs, owned = keel::move(owned)]() mutable {
            m_impl->RunBatchDelete(vfs, keel::move(owned));
        }, "cmdeck_cmd_bdel");
        if (th) {
            m_impl->worker = keel::move(th.value());
            return true;
        }
    }
    keel::Array<CommanderBatchItem> syncOwned{};
    syncOwned.reserve(items.size());
    for (keel::usize i = 0u; i < items.size(); ++i) syncOwned.push_back(items[i].Clone());
    m_impl->RunBatchDelete(vfs, keel::move(syncOwned));
    return true;
}

void CommanderJobRunner::ResolveConflict(CommanderConflictChoice choice) noexcept {
    {
        keel::LockGuard lock(m_impl->mutex);
        if (m_impl->waitingConflict) {
            m_impl->conflictReply = choice;
            m_impl->waitingConflict = false;
        }
    }
    m_impl->conflictCv.notify_all();
}

void CommanderJobRunner::RequestCancel() noexcept {
    m_impl->cancelRequested.store(1u);
    {
        keel::LockGuard lock(m_impl->mutex);
        if (m_impl->waitingConflict) {
            m_impl->conflictReply = CommanderConflictChoice::Abort;
            m_impl->waitingConflict = false;
        }
    }
    m_impl->conflictCv.notify_all();
}

CommanderJobSnapshot CommanderJobRunner::Snapshot() const {
    keel::LockGuard lock(m_impl->mutex);
    CommanderJobSnapshot out{};
    out.kind = m_impl->snap.kind;
    out.state = m_impl->snap.state;
    out.currentItem = m_impl->snap.currentItem.clone();
    out.conflictPath = m_impl->snap.conflictPath.clone();
    out.errorMsg = m_impl->snap.errorMsg.clone();
    out.resultTargetName = m_impl->snap.resultTargetName.clone();
    out.resultTargetDir = m_impl->snap.resultTargetDir.clone();
    out.filesDone = m_impl->snap.filesDone;
    out.filesTotal = m_impl->snap.filesTotal;
    out.bytesDone = m_impl->snap.bytesDone;
    out.bytesTotal = m_impl->snap.bytesTotal;
    out.throughputBytesPerSec = m_impl->snap.throughputBytesPerSec;
    return out;
}

void CommanderJobRunner::DismissFinished() noexcept {
    {
        keel::LockGuard lock(m_impl->mutex);
        if (m_impl->snap.IsFinished()) {
            m_impl->snap = CommanderJobSnapshot{};
        }
    }
    if (m_impl->worker.joinable()) {
        m_impl->worker.join();
    }
}

} // namespace cmdeck::commander
