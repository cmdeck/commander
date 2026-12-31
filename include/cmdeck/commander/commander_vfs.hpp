#pragma once

#include "guikit/style/syntax.hpp"
#include "keel/array.h"
#include "keel/core.h"
#include "keel/error.h"
#include "keel/function_ref.h"
#include "keel/optional.h"
#include "keel/ref.h"
#include "keel/result.h"
#include "keel/string.h"

namespace cmdeck::commander {

inline constexpr keel::usize kMaxEditableFileBytes = 4u * 1024u * 1024u; // 4 MiB guard before prompting
inline constexpr keel::usize kMaxViewerPreviewBytes = 64u * 1024u;
inline constexpr keel::usize kMaxPaneHistoryEntries = 10u;

enum class CommanderSortKey : keel::u8 {
    Name = 0u,
    DateModified,
    Type,
    Size,
};

enum class CommanderMode : keel::u8 {
    Panels = 0u,
    Viewer,
    Editor,
    Inspector,
};

struct CommanderDirEntry {
    keel::FixedString<192> name{};
    bool isDir = false;
    keel::u64 size = 0u;
    keel::i64 mtimeNs = 0;
};

struct CommanderVolume {
    keel::FixedString<48> label{};
    keel::String rootPath{};
    keel::u64 totalBytes = 0u;
    keel::u64 freeBytes = 0u;
    bool readOnly = false;
};

/// Platform- and VFS-agnostic storage interface for `CommanderWorkbench`.
/// Backed by `NativeCommanderVfs` on Windows/Linux/macOS desktop, or a custom adapter in `cmdeck/shell`.
class ICommanderVfs {
public:
    virtual ~ICommanderVfs() noexcept = default;

    virtual void ListVolumes(keel::Array<CommanderVolume>& out) = 0;
    [[nodiscard]] virtual keel::String DefaultLeftPath() = 0;
    [[nodiscard]] virtual keel::String DefaultRightPath() = 0;

    [[nodiscard]] virtual bool IsRootPath(keel::StringRef path) const noexcept = 0;
    [[nodiscard]] virtual keel::String NormalizePath(keel::StringRef baseDir, keel::StringRef rawInput) const = 0;
    [[nodiscard]] virtual keel::String ParentPath(keel::StringRef path) const = 0;
    [[nodiscard]] virtual keel::String JoinPath(keel::StringRef dir, keel::StringRef name) const = 0;

    [[nodiscard]] virtual bool PathExists(keel::StringRef path, bool& outIsDir) = 0;
    [[nodiscard]] virtual keel::Error ListDir(keel::StringRef dirPath, keel::Array<CommanderDirEntry>& out) = 0;

    [[nodiscard]] virtual keel::Error ReadTextPreview(
        keel::StringRef path,
        keel::usize maxBytes,
        keel::String& out
    ) = 0;
    [[nodiscard]] virtual keel::Error ReadEditableText(
        keel::StringRef path,
        keel::usize maxBytes,
        keel::String& out,
        bool& outIsBinary,
        bool& outTooLarge
    ) = 0;
    [[nodiscard]] virtual keel::Error WriteTextFile(keel::StringRef path, keel::StringRef content) = 0;

    [[nodiscard]] virtual keel::Error MakeDir(keel::StringRef dirPath) = 0;
    [[nodiscard]] virtual keel::Error RemoveSingle(keel::StringRef path, bool isDir) = 0;
    [[nodiscard]] virtual keel::Error RenamePath(keel::StringRef oldPath, keel::StringRef newPath) = 0;

    /// Copies a single file in chunks, invoking `onProgress(bytesCopiedInThisFile)` after each chunk.
    /// Return `false` from `onProgress` to abort and return `ErrorCode::Cancelled`.
    [[nodiscard]] virtual keel::Error CopyFileChunked(
        keel::StringRef srcPath,
        keel::StringRef dstPath,
        keel::FunctionRef<bool(keel::u64 chunkBytes)> onProgress
    ) = 0;

    /// Optional byte reader used when virtual paths are not directly accessible on the host OS disk.
    [[nodiscard]] virtual bool NeedsVirtualInspectReader() const noexcept { return false; }
    [[nodiscard]] virtual keel::Result<keel::Array<keel::u8>> ReadAllBytes(keel::StringRef path) {
        keel::discard(path);
        return keel::Error{keel::ErrorCode::NotSupported, 0};
    }
    [[nodiscard]] virtual keel::String ResolveHostInspectPath(keel::StringRef path) const {
        return keel::String::from(path);
    }
};

/// Native cross-platform OS filesystem implementation (`Windows` drive roots + `POSIX` mounts).
class NativeCommanderVfs final : public ICommanderVfs {
public:
    NativeCommanderVfs() = default;
    ~NativeCommanderVfs() noexcept override = default;

    void ListVolumes(keel::Array<CommanderVolume>& out) override;
    [[nodiscard]] keel::String DefaultLeftPath() override;
    [[nodiscard]] keel::String DefaultRightPath() override;

    [[nodiscard]] bool IsRootPath(keel::StringRef path) const noexcept override;
    [[nodiscard]] keel::String NormalizePath(keel::StringRef baseDir, keel::StringRef rawInput) const override;
    [[nodiscard]] keel::String ParentPath(keel::StringRef path) const override;
    [[nodiscard]] keel::String JoinPath(keel::StringRef dir, keel::StringRef name) const override;

    [[nodiscard]] bool PathExists(keel::StringRef path, bool& outIsDir) override;
    [[nodiscard]] keel::Error ListDir(keel::StringRef dirPath, keel::Array<CommanderDirEntry>& out) override;

    [[nodiscard]] keel::Error ReadTextPreview(
        keel::StringRef path,
        keel::usize maxBytes,
        keel::String& out
    ) override;
    [[nodiscard]] keel::Error ReadEditableText(
        keel::StringRef path,
        keel::usize maxBytes,
        keel::String& out,
        bool& outIsBinary,
        bool& outTooLarge
    ) override;
    [[nodiscard]] keel::Error WriteTextFile(keel::StringRef path, keel::StringRef content) override;

    [[nodiscard]] keel::Error MakeDir(keel::StringRef dirPath) override;
    [[nodiscard]] keel::Error RemoveSingle(keel::StringRef path, bool isDir) override;
    [[nodiscard]] keel::Error RenamePath(keel::StringRef oldPath, keel::StringRef newPath) override;
    [[nodiscard]] keel::Error CopyFileChunked(
        keel::StringRef srcPath,
        keel::StringRef dstPath,
        keel::FunctionRef<bool(keel::u64 chunkBytes)> onProgress
    ) override;
};

// Shared pure formatting, sorting, binary-detection, and syntax utilities.
[[nodiscard]] bool IsLikelyBinaryBytes(keel::ByteRef bytes) noexcept;
[[nodiscard]] keel::String FormatTextOrHexPreview(
    keel::ByteRef bytes,
    keel::usize maxTextBytes = 16384u,
    keel::usize maxHexBytes = 768u
);
[[nodiscard]] keel::StringRef FormatBytesCompact(keel::u64 bytes, char* buf, keel::usize cap) noexcept;
[[nodiscard]] keel::StringRef FormatMtimeShort(keel::i64 mtimeNs, char* buf, keel::usize cap) noexcept;
[[nodiscard]] keel::StringRef ClassifyEntryTypeLabel(const CommanderDirEntry& e) noexcept;
[[nodiscard]] bool IsHiddenFileName(keel::StringRef name) noexcept;
[[nodiscard]] bool StartsWithAsciiIcase(keel::StringRef text, keel::StringRef prefix) noexcept;
[[nodiscard]] keel::i32 CompareAsciiCaseInsensitive(keel::StringRef a, keel::StringRef b) noexcept;

void SortCommanderEntries(
    keel::Array<CommanderDirEntry>& entries,
    CommanderSortKey sortKey = CommanderSortKey::Name,
    bool sortAsc = true
) noexcept;
[[nodiscard]] keel::StringRef SortKeyToConfigToken(CommanderSortKey k) noexcept;
[[nodiscard]] CommanderSortKey ParseSortKeyConfigToken(keel::StringRef s) noexcept;
void ClampHiddenSortKey(
    bool showDateModified,
    bool showType,
    bool showSize,
    CommanderSortKey& sortKey
) noexcept;
void EnsureSortColumnVisible(
    CommanderSortKey sortKey,
    bool& showDateModified,
    bool& showType,
    bool& showSize
) noexcept;

[[nodiscard]] keel::Optional<guikit::SyntaxConfig> SyntaxForFilePath(keel::StringRef path) noexcept;
[[nodiscard]] bool HasExtensionIcase(keel::StringRef path, keel::StringRef dotExt) noexcept;

} // namespace cmdeck::commander
