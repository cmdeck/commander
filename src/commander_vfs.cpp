#include "cmdeck/commander/commander_vfs.hpp"

#include "keel/calendar.h"
#include "keel/format.h"
#include "keel/fs.h"
#include "keel/io.h"
#include "keel/number.h"

namespace cmdeck::commander {

namespace {

char AsciiLower(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? keel::as<char>(c - 'A' + 'a') : c;
}

bool IsWindowsDrivePrefix(keel::StringRef p) noexcept {
    return p.size() >= 2u &&
           ((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z')) &&
           p[1] == ':';
}

keel::String SlashNormalize(keel::StringRef raw) {
    keel::String tmp = keel::String::from(raw.trim());
    for (keel::usize i = 0u; i < tmp.size(); ++i) {
        if (tmp[i] == '\\') {
            tmp[i] = '/';
        }
    }
    if (IsWindowsDrivePrefix(tmp.as_ref())) {
        if (tmp[0] >= 'a' && tmp[0] <= 'z') {
            tmp[0] = keel::as<char>(tmp[0] - 'a' + 'A');
        }
        if (tmp.size() == 2u) {
            tmp.push_back('/');
        }
    }
    keel::String norm = keel::path_normalize(tmp.as_ref());
    if (IsWindowsDrivePrefix(norm.as_ref()) && norm.size() == 2u) {
        norm.push_back('/');
    }
    if (norm.empty()) {
        return keel::String::from("/");
    }
    return norm;
}

} // namespace

bool IsLikelyBinaryBytes(keel::ByteRef bytes) noexcept {
    const keel::usize checkLen = bytes.size() < 4096u ? bytes.size() : 4096u;
    if (checkLen == 0u) {
        return false;
    }
    keel::usize suspicious = 0u;
    for (keel::usize i = 0u; i < checkLen; ++i) {
        const keel::u8 b = bytes[i];
        if (b == 0u) {
            return true;
        }
        if (b < 7u || (b > 14u && b < 32u && b != 27u)) {
            ++suspicious;
        }
    }
    return (suspicious * 10u) > checkLen;
}

keel::String FormatTextOrHexPreview(
    keel::ByteRef bytes,
    keel::usize maxTextBytes,
    keel::usize maxHexBytes
) {
    if (!IsLikelyBinaryBytes(bytes)) {
        const keel::usize n = bytes.size() < maxTextBytes ? bytes.size() : maxTextBytes;
        keel::String out = keel::String::from(
            keel::StringRef(reinterpret_cast<const char*>(bytes.data()), n)
        );
        if (bytes.size() > n) {
            out.append("\n... [truncated preview] ...\n");
        }
        return out;
    }

    const keel::usize n = bytes.size() < maxHexBytes ? bytes.size() : maxHexBytes;
    keel::String hex = keel::format("[Binary preview: {} bytes total]\n\n", bytes.size());
    for (keel::usize off = 0u; off < n; off += 16u) {
        hex.append(keel::format("{:06X}  ", off).as_ref());
        for (keel::usize j = 0u; j < 16u; ++j) {
            if (off + j < n) {
                hex.append(keel::format("{:02X} ", bytes[off + j]).as_ref());
            } else {
                hex.append("   ");
            }
            if (j == 7u) hex.push_back(' ');
        }
        hex.append(" |");
        for (keel::usize j = 0u; j < 16u && (off + j) < n; ++j) {
            const keel::u8 b = bytes[off + j];
            hex.push_back((b >= 32u && b < 127u) ? keel::as<char>(b) : '.');
        }
        hex.append("|\n");
    }
    return hex;
}

keel::StringRef FormatBytesCompact(keel::u64 bytes, char* buf, keel::usize cap) noexcept {
    if (bytes < 1024ULL) {
        return keel::StringRef(buf, keel::format_buf(buf, cap, "{} B", bytes));
    }
    if (bytes < 1024ULL * 1024ULL) {
        return keel::StringRef(buf, keel::format_buf(buf, cap, "{:.1f} KiB", keel::as<keel::f64>(bytes) / 1024.0));
    }
    if (bytes < 1024ULL * 1024ULL * 1024ULL) {
        return keel::StringRef(buf, keel::format_buf(buf, cap, "{:.1f} MiB", keel::as<keel::f64>(bytes) / (1024.0 * 1024.0)));
    }
    return keel::StringRef(
        buf,
        keel::format_buf(
            buf,
            cap,
            "{:.2f} GiB",
            keel::as<keel::f64>(bytes) / (1024.0 * 1024.0 * 1024.0)
        )
    );
}

keel::StringRef FormatMtimeShort(keel::i64 mtimeNs, char* buf, keel::usize cap) noexcept {
    if (mtimeNs <= 0) {
        return keel::StringRef(buf, keel::format_buf(buf, cap, "-"));
    }
    const keel::i64 epochSec = mtimeNs / 1000000000LL;
    const keel::i64 days = (epochSec >= 0) ? (epochSec / 86400LL) : ((epochSec - 86399LL) / 86400LL);
    const keel::i64 rem = epochSec - days * 86400LL;
    keel::i64 yr = 1970;
    keel::i32 mo = 1;
    keel::i32 dy = 1;
    keel::civil_from_days(days, yr, mo, dy);
    const keel::i32 hr = keel::as<keel::i32>(rem / 3600LL);
    const keel::i32 mn = keel::as<keel::i32>((rem % 3600LL) / 60LL);
    return keel::StringRef(buf, keel::format_buf(buf, cap, "{:04d}-{:02d}-{:02d} {:02d}:{:02d}", yr, mo, dy, hr, mn));
}

bool HasExtensionIcase(keel::StringRef path, keel::StringRef dotExt) noexcept {
    if (path.size() < dotExt.size()) {
        return false;
    }
    const keel::usize start = path.size() - dotExt.size();
    for (keel::usize i = 0u; i < dotExt.size(); ++i) {
        if (AsciiLower(path[start + i]) != AsciiLower(dotExt[i])) {
            return false;
        }
    }
    return true;
}

keel::StringRef ClassifyEntryTypeLabel(const CommanderDirEntry& e) noexcept {
    if (e.isDir) {
        return "DIR";
    }
    const keel::StringRef n = e.name.as_ref();
    if (HasExtensionIcase(n, ".m")) return "M";
    if (HasExtensionIcase(n, ".mat")) return "MAT";
    if (HasExtensionIcase(n, ".h5") || HasExtensionIcase(n, ".hdf5") || HasExtensionIcase(n, ".nde")) return "HDF5";
    if (HasExtensionIcase(n, ".dcm") || HasExtensionIcase(n, ".dicom")) return "DICOM";
    if (HasExtensionIcase(n, ".wav") || HasExtensionIcase(n, ".flac") || HasExtensionIcase(n, ".mp3") ||
        HasExtensionIcase(n, ".aiff") || HasExtensionIcase(n, ".caf")) return "AUDIO";
    if (HasExtensionIcase(n, ".png") || HasExtensionIcase(n, ".jpg") || HasExtensionIcase(n, ".jpeg") ||
        HasExtensionIcase(n, ".webp") || HasExtensionIcase(n, ".tif") || HasExtensionIcase(n, ".tiff") ||
        HasExtensionIcase(n, ".bmp") || HasExtensionIcase(n, ".gif")) return "IMG";
    if (HasExtensionIcase(n, ".csv") || HasExtensionIcase(n, ".tsv")) return "CSV";
    if (HasExtensionIcase(n, ".xls") || HasExtensionIcase(n, ".xlsx")) return "XLS";
    if (HasExtensionIcase(n, ".app") || HasExtensionIcase(n, ".exe")) return "APP";
    if (HasExtensionIcase(n, ".drv") || HasExtensionIcase(n, ".efi")) return "SYS";
    if (HasExtensionIcase(n, ".json") || HasExtensionIcase(n, ".cfg") || HasExtensionIcase(n, ".toml") ||
        HasExtensionIcase(n, ".ini") || HasExtensionIcase(n, ".yaml") || HasExtensionIcase(n, ".yml")) return "CFG";
    if (HasExtensionIcase(n, ".md") || HasExtensionIcase(n, ".txt") || HasExtensionIcase(n, ".log")) return "TXT";
    if (HasExtensionIcase(n, ".cpp") || HasExtensionIcase(n, ".hpp") || HasExtensionIcase(n, ".c") ||
        HasExtensionIcase(n, ".h") || HasExtensionIcase(n, ".py")) return "SRC";
    keel::StringRef ext = keel::path_extension(n);
    if (!ext.empty() && ext[0] == '.') {
        ext = ext.substr(1u);
    }
    return ext.empty() ? "FILE" : ext;
}

bool IsHiddenFileName(keel::StringRef name) noexcept {
    return !name.empty() && name[0] == '.' && name != "." && name != "..";
}

bool StartsWithAsciiIcase(keel::StringRef text, keel::StringRef prefix) noexcept {
    if (prefix.size() > text.size()) {
        return false;
    }
    for (keel::usize i = 0u; i < prefix.size(); ++i) {
        if (AsciiLower(text[i]) != AsciiLower(prefix[i])) {
            return false;
        }
    }
    return true;
}

keel::i32 CompareAsciiCaseInsensitive(keel::StringRef a, keel::StringRef b) noexcept {
    const keel::usize n = a.size() < b.size() ? a.size() : b.size();
    for (keel::usize i = 0u; i < n; ++i) {
        const char ca = AsciiLower(a[i]);
        const char cb = AsciiLower(b[i]);
        if (ca < cb) return -1;
        if (ca > cb) return 1;
    }
    if (a.size() < b.size()) return -1;
    if (a.size() > b.size()) return 1;
    return 0;
}

void SortCommanderEntries(
    keel::Array<CommanderDirEntry>& entries,
    CommanderSortKey sortKey,
    bool sortAsc
) noexcept {
    if (entries.size() <= 1u) {
        return;
    }
    const keel::i32 sign = sortAsc ? 1 : -1;
    auto comparePair = [&](const CommanderDirEntry& a, const CommanderDirEntry& b) noexcept -> keel::i32 {
        if (a.isDir != b.isDir) {
            return a.isDir ? -1 : 1;
        }
        keel::i32 cmp = 0;
        switch (sortKey) {
            case CommanderSortKey::DateModified:
                cmp = (a.mtimeNs < b.mtimeNs) ? -1 : (a.mtimeNs > b.mtimeNs ? 1 : 0);
                break;
            case CommanderSortKey::Type:
                cmp = CompareAsciiCaseInsensitive(ClassifyEntryTypeLabel(a), ClassifyEntryTypeLabel(b));
                break;
            case CommanderSortKey::Size:
                cmp = (a.size < b.size) ? -1 : (a.size > b.size ? 1 : 0);
                break;
            case CommanderSortKey::Name:
            default:
                break;
        }
        if (cmp == 0) {
            cmp = CompareAsciiCaseInsensitive(a.name.as_ref(), b.name.as_ref());
        }
        return cmp * sign;
    };

    for (keel::usize gap = entries.size() / 2u; gap > 0u; gap /= 2u) {
        for (keel::usize i = gap; i < entries.size(); ++i) {
            const CommanderDirEntry temp = entries[i];
            keel::usize j = i;
            while (j >= gap && comparePair(entries[j - gap], temp) > 0) {
                entries[j] = entries[j - gap];
                j -= gap;
            }
            entries[j] = temp;
        }
    }
}

keel::StringRef SortKeyToConfigToken(CommanderSortKey k) noexcept {
    switch (k) {
        case CommanderSortKey::DateModified: return "date";
        case CommanderSortKey::Type:         return "type";
        case CommanderSortKey::Size:         return "size";
        case CommanderSortKey::Name:
        default:                             return "name";
    }
}

CommanderSortKey ParseSortKeyConfigToken(keel::StringRef s) noexcept {
    const keel::StringRef t = s.trim();
    if (t == "date") return CommanderSortKey::DateModified;
    if (t == "type") return CommanderSortKey::Type;
    if (t == "size") return CommanderSortKey::Size;
    return CommanderSortKey::Name;
}

void ClampHiddenSortKey(
    bool showDateModified,
    bool showType,
    bool showSize,
    CommanderSortKey& sortKey
) noexcept {
    if (sortKey == CommanderSortKey::DateModified && !showDateModified) {
        sortKey = CommanderSortKey::Name;
    } else if (sortKey == CommanderSortKey::Type && !showType) {
        sortKey = CommanderSortKey::Name;
    } else if (sortKey == CommanderSortKey::Size && !showSize) {
        sortKey = CommanderSortKey::Name;
    }
}

void EnsureSortColumnVisible(
    CommanderSortKey sortKey,
    bool& showDateModified,
    bool& showType,
    bool& showSize
) noexcept {
    if (sortKey == CommanderSortKey::DateModified) showDateModified = true;
    else if (sortKey == CommanderSortKey::Type) showType = true;
    else if (sortKey == CommanderSortKey::Size) showSize = true;
}

keel::Optional<guikit::SyntaxConfig> SyntaxForFilePath(keel::StringRef path) noexcept {
    if (HasExtensionIcase(path, ".m")) {
        return guikit::SyntaxConfig::Matlab();
    }
    if (HasExtensionIcase(path, ".cpp") || HasExtensionIcase(path, ".hpp") ||
        HasExtensionIcase(path, ".cc") || HasExtensionIcase(path, ".c") || HasExtensionIcase(path, ".h")) {
        return guikit::SyntaxConfig::Cpp();
    }
    if (HasExtensionIcase(path, ".py")) {
        return guikit::SyntaxConfig::Python();
    }
    if (HasExtensionIcase(path, ".json")) {
        return guikit::SyntaxConfig::Json();
    }
    if (HasExtensionIcase(path, ".yml") || HasExtensionIcase(path, ".yaml") ||
        HasExtensionIcase(path, ".toml") || HasExtensionIcase(path, ".ini")) {
        return guikit::SyntaxConfig::Yaml();
    }
    if (HasExtensionIcase(path, ".xml") || HasExtensionIcase(path, ".html") || HasExtensionIcase(path, ".svg")) {
        return guikit::SyntaxConfig::Xml();
    }
    if (HasExtensionIcase(path, ".sh")) {
        return guikit::SyntaxConfig::Shell();
    }
    if (HasExtensionIcase(path, ".ps1")) {
        return guikit::SyntaxConfig::PowerShell();
    }
    if (HasExtensionIcase(path, ".cmake")) {
        return guikit::SyntaxConfig::Cmake();
    }
    return keel::kNullOpt;
}

// ============================================================================
// NativeCommanderVfs
// ============================================================================

void NativeCommanderVfs::ListVolumes(keel::Array<CommanderVolume>& out) {
    out.clear();
    if (auto mountsRes = keel::fs_list_mounts()) {
        const auto& mounts = mountsRes.value();
        for (keel::usize i = 0u; i < mounts.size(); ++i) {
            keel::String root = SlashNormalize(mounts[i].mount_point.as_ref());
            if (root.empty()) {
                continue;
            }
            CommanderVolume vol{};
            if (IsWindowsDrivePrefix(root.as_ref())) {
                vol.label.assign(root.as_ref().substr(0u, 2u));
            } else if (root == "/") {
                vol.label.assign("/");
            } else {
                const keel::StringRef base = keel::path_basename(root.as_ref());
                vol.label.assign(base.empty() ? root.as_ref() : base);
            }
            vol.rootPath = keel::move(root);
            vol.totalBytes = mounts[i].total_bytes;
            vol.freeBytes = mounts[i].available_bytes > 0u ? mounts[i].available_bytes : mounts[i].free_bytes;
            vol.readOnly = mounts[i].read_only;
            out.push_back(keel::move(vol));
        }
    }
    if (auto homeRes = keel::fs_home_dir()) {
        keel::String home = SlashNormalize(homeRes.value().as_ref());
        bool exists = false;
        for (keel::usize i = 0u; i < out.size(); ++i) {
            if (out[i].rootPath == home) {
                exists = true;
                break;
            }
        }
        if (!exists && keel::fs_is_dir(home.as_ref())) {
            CommanderVolume hv{};
            hv.label.assign("Home");
            hv.rootPath = keel::move(home);
            out.push_back(keel::move(hv));
        }
    }
    if (out.empty()) {
        CommanderVolume fallback{};
        fallback.label.assign("/");
        fallback.rootPath = DefaultLeftPath();
        out.push_back(keel::move(fallback));
    }
}

keel::String NativeCommanderVfs::DefaultLeftPath() {
    if (auto cwd = keel::fs_current_dir()) {
        return SlashNormalize(cwd.value().as_ref());
    }
    if (auto home = keel::fs_home_dir()) {
        return SlashNormalize(home.value().as_ref());
    }
    return keel::String::from("/");
}

keel::String NativeCommanderVfs::DefaultRightPath() {
    if (auto home = keel::fs_home_dir()) {
        keel::String h = SlashNormalize(home.value().as_ref());
        if (h != DefaultLeftPath()) {
            return h;
        }
    }
    return DefaultLeftPath();
}

bool NativeCommanderVfs::IsRootPath(keel::StringRef path) const noexcept {
    const keel::StringRef p = path.trim();
    if (p.empty() || p == "/") {
        return true;
    }
    if (IsWindowsDrivePrefix(p)) {
        return p.size() == 2u || (p.size() == 3u && (p[2] == '/' || p[2] == '\\'));
    }
    return false;
}

keel::String NativeCommanderVfs::NormalizePath(keel::StringRef baseDir, keel::StringRef rawInput) const {
    const keel::StringRef trimmed = rawInput.trim();
    if (trimmed.empty()) {
        return SlashNormalize(baseDir);
    }
    if (trimmed[0] == '/' || trimmed[0] == '\\' || IsWindowsDrivePrefix(trimmed)) {
        return SlashNormalize(trimmed);
    }
    const keel::String joined = keel::path_join(baseDir, trimmed);
    return SlashNormalize(joined.as_ref());
}

keel::String NativeCommanderVfs::ParentPath(keel::StringRef path) const {
    keel::String norm = SlashNormalize(path);
    if (IsRootPath(norm.as_ref())) {
        return norm;
    }
    const keel::StringRef dir = keel::path_dirname(norm.as_ref());
    if (dir.empty()) {
        return norm;
    }
    return SlashNormalize(dir);
}

keel::String NativeCommanderVfs::JoinPath(keel::StringRef dir, keel::StringRef name) const {
    return SlashNormalize(keel::path_join(dir, name).as_ref());
}

bool NativeCommanderVfs::PathExists(keel::StringRef path, bool& outIsDir) {
    auto st = keel::fs_stat(path);
    if (!st) {
        outIsDir = false;
        return false;
    }
    outIsDir = st.value().is_dir;
    return true;
}

keel::Error NativeCommanderVfs::ListDir(keel::StringRef dirPath, keel::Array<CommanderDirEntry>& out) {
    out.clear();
    return keel::fs_read_dir(dirPath, [&](const keel::DirEntry& de) -> bool {
        CommanderDirEntry item{};
        item.name.assign(de.name);
        item.isDir = de.is_dir;
        if (auto st = keel::fs_stat(de.full_path)) {
            item.isDir = st.value().is_dir;
            item.size = st.value().is_dir ? 0u : st.value().size;
            item.mtimeNs = st.value().mtime_ns;
        }
        out.push_back(item);
        return true;
    });
}

keel::Error NativeCommanderVfs::ReadTextPreview(
    keel::StringRef path,
    keel::usize maxBytes,
    keel::String& out
) {
    out.clear();
    auto fRes = keel::File::open(path, keel::FileMode::Read);
    if (!fRes) {
        return fRes.error();
    }
    keel::Array<keel::u8> buf{};
    buf.resize(maxBytes);
    auto nRes = fRes.value().read(keel::MutByteRef(buf.data(), buf.size()));
    if (!nRes) {
        return nRes.error();
    }
    out = FormatTextOrHexPreview(keel::ByteRef(buf.data(), nRes.value()), maxBytes, 768u);
    return keel::Error::ok();
}

keel::Error NativeCommanderVfs::ReadEditableText(
    keel::StringRef path,
    keel::usize maxBytes,
    keel::String& out,
    bool& outIsBinary,
    bool& outTooLarge
) {
    out.clear();
    outIsBinary = false;
    outTooLarge = false;

    auto stRes = keel::fs_stat(path);
    if (!stRes) {
        return stRes.error();
    }
    if (stRes.value().size > maxBytes) {
        outTooLarge = true;
        return keel::Error::ok();
    }
    auto bytesRes = keel::fs_read_file(path);
    if (!bytesRes) {
        return bytesRes.error();
    }
    if (IsLikelyBinaryBytes(bytesRes.value().as_ref())) {
        outIsBinary = true;
        return keel::Error::ok();
    }
    out = keel::String::from(keel::StringRef(
        reinterpret_cast<const char*>(bytesRes.value().data()),
        bytesRes.value().size()
    ));
    return keel::Error::ok();
}

keel::Error NativeCommanderVfs::WriteTextFile(keel::StringRef path, keel::StringRef content) {
    return keel::fs_write_text_atomic(path, content);
}

keel::Error NativeCommanderVfs::MakeDir(keel::StringRef dirPath) {
    return keel::fs_create_dirs(dirPath);
}

keel::Error NativeCommanderVfs::RemoveSingle(keel::StringRef path, bool isDir) {
    keel::discard(isDir);
    return keel::fs_remove(path);
}

keel::Error NativeCommanderVfs::RenamePath(keel::StringRef oldPath, keel::StringRef newPath) {
    return keel::fs_move(oldPath, newPath);
}

keel::Error NativeCommanderVfs::CopyFileChunked(
    keel::StringRef srcPath,
    keel::StringRef dstPath,
    keel::FunctionRef<bool(keel::u64 chunkBytes)> onProgress
) {
    auto inRes = keel::File::open(srcPath, keel::FileMode::Read);
    if (!inRes) {
        return inRes.error();
    }
    const keel::String parentDir = ParentPath(dstPath);
    if (!parentDir.empty() && !keel::fs_is_dir(parentDir.as_ref())) {
        keel::discard(keel::fs_create_dirs(parentDir.as_ref()));
    }
    auto outRes = keel::File::open(dstPath, keel::FileMode::Write);
    if (!outRes) {
        return outRes.error();
    }

    constexpr keel::usize kChunkBytes = 256u * 1024u;
    keel::Array<keel::u8> chunk{};
    chunk.resize(kChunkBytes);

    for (;;) {
        auto nRes = inRes.value().read(keel::MutByteRef(chunk.data(), chunk.size()));
        if (!nRes) {
            keel::discard(outRes.value().close());
            keel::discard(keel::fs_remove(dstPath));
            return nRes.error();
        }
        const keel::usize n = nRes.value();
        if (n == 0u) {
            break;
        }
        outRes.value().write(keel::ByteRef(chunk.data(), n));
        if (outRes.value().sticky_error().is_err()) {
            const keel::Error err = outRes.value().sticky_error();
            keel::discard(outRes.value().close());
            keel::discard(keel::fs_remove(dstPath));
            return err;
        }
        if (onProgress && !onProgress(keel::as<keel::u64>(n))) {
            keel::discard(outRes.value().close());
            keel::discard(keel::fs_remove(dstPath));
            return keel::Error{keel::ErrorCode::Cancelled, 0};
        }
    }

    return outRes.value().close();
}

} // namespace cmdeck::commander
