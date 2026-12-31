// ===========================================================================
// Teaching raylib's own loaders to read the pack.
//
// Without this, LoadTexture(RMP_RESOURCES_PATH "player.png") works in development
// and comes back 0x0 in a release, because a release ships resources.rres and
// not the loose files. That is the worst shape a bug can have. With it, every
// raylib call that reads a file — LoadTexture, LoadModel, LoadShader,
// LoadFont, and the .mtl and textures an .obj pulls in behind your back —
// finds the packed copy.
//
// Two details make this safe rather than clever:
//
//   * raylib returns the callback's result verbatim. rcore.c reads
//     `if (loadFileData) return loadFileData(fileName, dataSize);` — there is
//     no fallback to the filesystem behind it. So a miss has to delegate by
//     hand, and the exact way to delegate is to unhook, call raylib, and hook
//     back. That runs raylib's own reader, including the Android one, where
//     fopen is redirected into the APK's asset manager and stdio of our own
//     would find nothing.
//   * The hook is only installed when a pack is actually open. A development
//     build behaves precisely as it did before.
// ===========================================================================

#include <raylib.h>

#include "../internal.h"
#include "pack_internal.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib> // RL_MALLOC/RL_FREE expand to malloc/free; raylib.h does not include this
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rmp::assets::detail {

namespace {

struct {
    bool installed = false;
} hook;

// The name inside the pack that `path` means, if the hook answers for it:
// rres::packed_name() against the resources folder.
std::optional<std::string> packed_name(std::string_view path) {
    return rres::packed_name(rmp::assets::detail::resources_root(), path);
}

<<<<<<< HEAD
// Whether raylib hands a file of that name to stb_image, which goes by what is in it.
bool read_by_its_bytes(const char *file_name) {
    return IsFileExtension(file_name, ".png;.jpg;.jpeg;.bmp;.tga;.gif;.psd");
=======
void put_big(rres::Bytes &out, std::uint32_t value) {
    for (const unsigned shift : { 24U, 16U, 8U, 0U })
        out.push_back(static_cast<std::uint8_t>(value >> shift));
}

void put_chunk(rres::Bytes &out, std::string_view tag, const rres::Bytes &data) {
    put_big(out, static_cast<std::uint32_t>(data.size()));
    rres::Bytes counted(tag.begin(), tag.end());
    counted.insert(counted.end(), data.begin(), data.end());
    out.insert(out.end(), counted.begin(), counted.end());
    put_big(out, ComputeCRC32(counted.data(), static_cast<int>(counted.size())));
}

// A picture as a PNG with nothing compressed: it goes from here to stb_image and no
// further. raylib's own writer brings its encoder and every conversion of a pixel there
// is, 218 KB of a release, for this.
rres::Bytes png_of(const ::Image &image) {
    // Not GetImageColor(), which makes 248 of the most a colour of 5 bits has.
    const auto each = static_cast<std::size_t>(GetPixelDataSize(1, 1, image.format));
    const auto pixels =
        rmp::detail::counted(static_cast<const std::uint8_t *>(image.data),
                             GetPixelDataSize(image.width, image.height, image.format));
    // Each row after a byte that says it is as it is.
    rres::Bytes rows;
    rows.reserve(static_cast<std::size_t>(image.height) *
                 (1 + static_cast<std::size_t>(image.width) * 4));
    const std::size_t row = static_cast<std::size_t>(image.width) * each;
    for (std::size_t at = 0; at < pixels.size(); at += each) {
        if (at % row == 0) rows.push_back(0);
        const Color c = GetPixelColor(&pixels[at], image.format);
        rows.insert(rows.end(), { c.r, c.g, c.b, c.a });
    }
    // zlib's two bytes, and then blocks that hold up to 65535 as they come.
    constexpr std::size_t MOST = 65535;
    rres::Bytes data{ 0x78, 0x01 };
    std::uint32_t a = 1; // Adler-32, which ends it
    std::uint32_t b = 0;
    for (const std::uint8_t byte : rows) {
        a = (a + byte) % 65521;
        b = (b + a) % 65521;
    }
    for (std::size_t at = 0; at < rows.size(); at += MOST) {
        const std::span block =
            std::span(rows).subspan(at, std::min(MOST, rows.size() - at));
        const auto size = static_cast<std::uint32_t>(block.size());
        data.push_back(at + MOST >= rows.size() ? 1 : 0);
        for (const std::uint32_t half : { size, ~size })
            data.insert(data.end(),
                        { static_cast<std::uint8_t>(half & 0xFFU),
                          static_cast<std::uint8_t>((half >> 8U) & 0xFFU) });
        data.insert(data.end(), block.begin(), block.end());
    }
    put_big(data, (b << 16U) | a);

    rres::Bytes head;
    put_big(head, static_cast<std::uint32_t>(image.width));
    put_big(head, static_cast<std::uint32_t>(image.height));
    head.insert(head.end(), { 8, 6, 0, 0, 0 }); // eight bits of each, and it has alpha
    rres::Bytes out{ 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
    put_chunk(out, "IHDR", head);
    put_chunk(out, "IDAT", data);
    put_chunk(out, "IEND", {});
    return out;
>>>>>>> ccr-efc98317-t8ebp2-cd
}

// The pack may hold a picture that is decoded already (an IMGE chunk), and raylib asks
// for the bytes of a file: they are a PNG's again. rmp::assets takes the picture as it
// is; this is for LoadTexture() and for the pages of a .fnt.
<<<<<<< HEAD
unsigned char *picture_as_a_file(const char *name, int *size) {
    ::Image image = pack_read_decoded(name);
    if (image.data == nullptr) return nullptr;
    // The one format that is every other's, and the exporter is wrong about most.
    ImageFormat(&image, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8);
    unsigned char *data = image.format == PIXELFORMAT_UNCOMPRESSED_R8G8B8A8
        ? ExportImageToMemory(image, ".png", size)
        : nullptr;
    UnloadImage(image);
    return data;
=======
rres::Bytes picture_as_a_file(std::string_view name) {
    const ::Image image = pack_read_decoded(name);
    // What only a graphics card decodes has no pixels to write. The size fits an int: the
    // pack has no picture of more than INT_MAX / 16 pixels, and each is four bytes here.
    rres::Bytes file;
    if (image.data != nullptr && image.format < PIXELFORMAT_COMPRESSED_DXT1_RGB)
        file = png_of(image);
    UnloadImage(image);
    return file;
>>>>>>> ccr-efc98317-t8ebp2-cd
}

unsigned char *hooked_load_file_data(const char *file_name, int *data_size) {
    if (file_name != nullptr) {
        if (const std::optional<std::string> name = packed_name(file_name)) {
            int size = 0;
            unsigned char *data = pack_read(name->c_str(), &size);
            // raylib reads an empty file as no data at all, and so does this.
            if (data != nullptr && size == 0) {
                UnloadFileData(data);
                data = nullptr;
            }
<<<<<<< HEAD
            if (data == nullptr && read_by_its_bytes(file_name))
                data = picture_as_a_file(name->c_str(), &size);
=======
            // Those raylib hands to stb_image, which goes by what is in the file.
            if (data == nullptr &&
                IsFileExtension(file_name, ".png;.jpg;.jpeg;.bmp;.tga;.gif;.psd")) {
                const rres::Bytes file = picture_as_a_file(*name);
                size = static_cast<int>(file.size());
                if (size > 0) {
                    data = static_cast<unsigned char *>(
                        MemAlloc(static_cast<unsigned int>(size)));
                }
                if (data != nullptr) std::memcpy(data, file.data(), file.size());
            }
>>>>>>> ccr-efc98317-t8ebp2-cd
            if (data != nullptr) {
                if (data_size != nullptr) *data_size = size;
                return data;
            }
        }
    }

    SetLoadFileDataCallback(nullptr);
    unsigned char *data = ::LoadFileData(file_name, data_size);
    SetLoadFileDataCallback(hooked_load_file_data);
    return data;
}

char *hooked_load_file_text(const char *file_name) {
    if (file_name != nullptr) {
        if (const std::optional<std::string> name = packed_name(file_name)) {
            int size = 0;
            unsigned char *data = pack_read(name->c_str(), &size);
            if (data != nullptr && size == 0) { // raylib's empty file: no text at all
                UnloadFileData(data);
                data = nullptr;
            }
            if (data != nullptr) {
                // LoadFileText's contract is a NUL-terminated string. The pack
                // stores the file byte for byte, without one.
                // raylib's contract, not ours: LoadFileText's caller frees this
                // with UnloadFileText, i.e. RL_FREE, so it has to come from
                // RL_MALLOC. The one place in the framework that owns by hand.
                // NOLINTNEXTLINE(cppcoreguidelines-owning-memory,cppcoreguidelines-no-malloc)
                char *text =
                    static_cast<char *>(RL_MALLOC(static_cast<size_t>(size) + 1));
                if (text != nullptr) {
                    std::memcpy(text, data, static_cast<size_t>(size));
                    rmp::detail::counted(text, size + 1).back() = '\0';
                }
                RL_FREE( // NOLINT(cppcoreguidelines-owning-memory,cppcoreguidelines-no-malloc)
                    data); // NOLINT(cppcoreguidelines-owning-memory,cppcoreguidelines-no-malloc)
                if (text != nullptr) return text;
            }
        }
    }

    SetLoadFileTextCallback(nullptr);
    char *text = ::LoadFileText(file_name);
    SetLoadFileTextCallback(hooked_load_file_text);
    return text;
}

} // namespace

// True when `path` is a file directly inside RMP_RESOURCES_PATH.
//
// The pack is keyed by bare file name, so matching on the name alone would let
// a save file called level1.json anywhere on disk be answered with the packed
// level1.json instead. Requiring the directory to match keeps the hook to the
// files it is responsible for; anything else falls through to the real reader.
// And only the folder itself: it used to claim every path that STARTED with
// it, so "resources/sub/x.png" -- shipped beside the pack, which has no
// subfolders -- was answered with the packed "x.png", a different file, and
// "resources/../saves/level1.json" with the packed level1.json.
//
// '\' and '/' compare equal on Windows. CMake writes RMP_RESOURCES_PATH with
// forward slashes on every platform, but nothing stops a Windows user writing
// RMP_RESOURCES_PATH "art\\x.png" — and a miss here sends them to the loose file,
// which is exactly what a packaged release does not ship. Elsewhere a backslash
// is a letter of a file's name, as it is to the system.
//
// Android sets RMP_RESOURCES_PATH to "" -- every asset is at the root of the
// APK's assets/. An empty prefix used to match EVERY path, including an
// absolute one into the app's internal storage, and the pack IS packaged into
// assets/ there: a save file named like a packed resource would have been
// answered with the shipped copy on every load. With no folder to compare,
// "inside resources/" is "a bare file name", which is the same rule.
bool in_resources_dir(const char *path) {
    return path != nullptr && packed_name(path).has_value();
}

void install_loader_hook() {
    if (hook.installed) return;
    SetLoadFileDataCallback(hooked_load_file_data);
    SetLoadFileTextCallback(hooked_load_file_text);
    hook.installed = true;
    TraceLog(LOG_INFO, "ASSETS: raylib's own loaders will read the pack too");
}

void remove_loader_hook() {
    if (!hook.installed) return;
    SetLoadFileDataCallback(nullptr);
    SetLoadFileTextCallback(nullptr);
    hook.installed = false;
}

} // namespace rmp::assets::detail
