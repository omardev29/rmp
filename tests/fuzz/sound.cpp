// ---------------------------------------------------------------------------
// The sounds and the music a game opens, fuzzed: LoadWaveFromMemory() and
// LoadSoundFromWave(), which are an effect of rmp::audio, and LoadMusicStreamFromMemory()
// and what plays it, which are its music -- over dr_wav, stb_vorbis, dr_mp3, qoa.h and
// dr_flac.
//
// An input is a byte -- the format, and whether it is an effect or the music -- and then
// the file.
//
// The oracle: whatever the bytes, there is no sound, or there is one with every sample
// it says it has; and a music plays, goes back, goes forward and stops, and each of
// those ends -- raylib's loop asked a file with no sample in it for one for ever.
//
// The device is miniaudio's null one where there is no other (InitAudioDevice() in our
// raylib): it takes the samples and makes no noise.
//
// Not fuzzed: what a sound costs. A header of a few bytes may say an hour, or a sample
// a second that has to be 48 000.
//
//   bash tools/fuzz.sh replay sound        every committed input, once
//   bash tools/fuzz.sh run sound 60        a minute of libFuzzer
// ---------------------------------------------------------------------------

#include "harness.h"

#include <raylib.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

using rmp::test::fuzz::require;

// Of what the device is given, 48 000 a second: ten seconds.
constexpr std::uint64_t MAX_FRAMES = 1U << 19;

// Every sample raylib would convert, read: a sound shorter than it says is a read past
// its end, which ASan sees.
void read_all(const Wave &wave) {
    const std::size_t bytes = std::size_t{ wave.frameCount } * wave.channels *
        (std::size_t{ wave.sampleSize } / 8);
    const std::span<const std::uint8_t> samples(
        static_cast<const std::uint8_t *>(wave.data), bytes);
    std::uint8_t sum = 0;
    for (const std::uint8_t byte : samples) sum = static_cast<std::uint8_t>(sum ^ byte);
    volatile std::uint8_t sink = sum;
    (void)sink;
}

void as_an_effect(const std::string &format, std::span<const std::uint8_t> file) {
    const Wave wave =
        LoadWaveFromMemory(format.c_str(), file.data(), static_cast<int>(file.size()));
    if (wave.data != nullptr) {
        require(wave.sampleSize == 8 || wave.sampleSize == 16 || wave.sampleSize == 32,
                "a sample has a size raylib knows");
        read_all(wave);
        const std::uint64_t rate = wave.sampleRate > 0 ? wave.sampleRate : 1;
        if (std::uint64_t{ wave.frameCount } * 48000 / rate < MAX_FRAMES) {
            const ::Sound sound = LoadSoundFromWave(wave);
            UnloadSound(sound);
        }
    }
    UnloadWave(wave);
}

void as_the_music(const std::string &format, std::span<const std::uint8_t> file,
                  bool looping) {
    Music music = LoadMusicStreamFromMemory(format.c_str(), file.data(),
                                            static_cast<int>(file.size()));
    if (music.stream.buffer != nullptr) {
        music.looping = looping;
        PlayMusicStream(music);
        UpdateMusicStream(music);
        // A seek marks both halves of the buffer as played: the next update fills them.
        for (const float place : { 0.0f, 0.01f, 1.0f, 0.0f }) {
            SeekMusicStream(music, place);
            UpdateMusicStream(music);
        }
        StopMusicStream(music);
        PlayMusicStream(music);
        UpdateMusicStream(music);
    }
    UnloadMusicStream(music);
}

} // namespace

// NOLINTNEXTLINE(readability-identifier-naming): libFuzzer's name
extern "C" int LLVMFuzzerInitialize(int * /*argc*/, char *** /*argv*/) {
    rmp::test::fuzz::initialize();
    InitAudioDevice();
    require(IsAudioDeviceReady(), "there is a device, the null one at least");
    SetMasterVolume(0);
    std::atexit([] { CloseAudioDevice(); });
    return 0;
}

// NOLINTNEXTLINE(readability-identifier-naming): libFuzzer's name
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
    const std::span<const std::uint8_t> input = rmp::test::fuzz::input({ data, size });
    if (input.empty()) return 0;
    constexpr std::array<std::string_view, 4> FORMATS = { ".wav", ".ogg", ".mp3",
                                                          ".qoa" };
    const std::string format(
        (input[0] & 16U) != 0 ? ".flac" : FORMATS.at(input[0] % FORMATS.size()));
    // A buffer of its own, aligned as the loaders' are, with nothing after its end.
    const std::vector<std::uint8_t> file(input.begin() + 1, input.end());
    if ((input[0] & 4U) == 0) {
        as_an_effect(format, file);
    } else {
        as_the_music(format, file, (input[0] & 8U) != 0);
    }
    return 0;
}
