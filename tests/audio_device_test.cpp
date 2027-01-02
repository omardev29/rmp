// ---------------------------------------------------------------------------
// rmp::audio against a REAL device, read back from the mixer.
//
// tests/audio_test.cpp covers everything that needs no device. What it cannot
// see is what the mixer does with our calls -- and that is where the first
// review of rmp::audio found its worst bugs: the pan was raylib 5's range,
// so every default play leaned three quarters to the right; play() changed
// the volume of the game's own rmp::Sound; a jingle played once could never
// be played again. None of those is visible without listening.
//
// So this listens. The master volume goes to zero -- nothing reaches the
// speakers -- and AttachAudioMixedProcessor() hands the test every mixed
// frame before miniaudio applies that master volume. Left and right energy
// are summed over a window and compared.
//
// Where there is no device at all the tests say so and return. miniaudio
// keeps its null backend, so on most CI runners there IS a device, silent,
// and these run there too.
// ---------------------------------------------------------------------------

#include <doctest.h>

#include "../src/rmp/audio/audio_internal.h"
#include "../src/rmp/internal.h"

#include <rmp/assets.h>
#include <rmp/audio.h>
#include <rmp/object.h> // rmp::Callback, the report sink

#include <raylib.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <mutex>
#include <numbers>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace {

struct Energy {
    double left = 0;
    double right = 0;
    double frames = 0;
    [[nodiscard]] double total() const { return left + right; }
    // Of each frame: the same however long the machine took to wait.
    [[nodiscard]] double loudness() const { return total() / std::max(frames, 1.0); }
};

// What the mixer has played, written on the audio thread under the lock.
struct {
    std::mutex lock;
    Energy energy;
} mixed;

// On the audio thread: raylib mixes in 32-bit float, two channels.
// NOLINTNEXTLINE(misc-const-correctness): the signature raylib calls
void capture(void *buffer, unsigned int frames) {
    const auto *samples = static_cast<const float *>(buffer);
    double l = 0;
    double r = 0;
    for (unsigned int i = 0; i < frames; ++i) {
        const float left = samples[2 * static_cast<std::size_t>(i)];
        const float right = samples[2 * static_cast<std::size_t>(i) + 1];
        l += static_cast<double>(left) * left;
        r += static_cast<double>(right) * right;
    }
    const std::scoped_lock hold(mixed.lock);
    mixed.energy.left += l;
    mixed.energy.right += r;
    mixed.energy.frames += frames;
}

Energy take() {
    const std::scoped_lock hold(mixed.lock);
    const Energy e = mixed.energy;
    mixed.energy = Energy{};
    return e;
}

void wait(double seconds) {
    // The music stream has to be fed while time passes, as the app does.
    const auto until =
        std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
    while (std::chrono::steady_clock::now() < until) {
        rmp::audio::detail::update();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

// A mono 16-bit WAV of a sine, written by hand so the test owns its input.
void write_tone(const fs::path &path, double seconds, double hz) {
    const int rate = 44100;
    const auto frames = static_cast<std::uint32_t>(seconds * rate);
    std::ofstream f(path, std::ios::binary);
    REQUIRE(f.good());
    const auto u32 = [&f](std::uint32_t v) {
        f.write(reinterpret_cast<const char *>(&v), 4);
    };
    const auto u16 = [&f](std::uint16_t v) {
        f.write(reinterpret_cast<const char *>(&v), 2);
    };
    f.write("RIFF", 4);
    u32(36 + frames * 2);
    f.write("WAVEfmt ", 8);
    u32(16);
    u16(1); // PCM
    u16(1); // mono
    u32(rate);
    u32(rate * 2);
    u16(2);
    u16(16);
    f.write("data", 4);
    u32(frames * 2);
    for (std::uint32_t i = 0; i < frames; ++i) {
        const double s = 0.5 * std::sin(2 * std::numbers::pi * hz * i / rate);
        u16(static_cast<std::uint16_t>(static_cast<std::int16_t>(s * 32767)));
    }
}

// The same sine in a WAV of any other sample: whole numbers of 8 or 24 bits, floats of 32
// or 64. With no seconds it is a file that is right and has nothing in it.
void write_tone_of(const fs::path &path, std::uint16_t bits, bool floats,
                   double seconds) {
    const std::uint32_t rate = 44100;
    const auto frames = static_cast<std::uint32_t>(seconds * rate);
    const std::uint32_t bytes = bits / 8U;
    std::ofstream f(path, std::ios::binary);
    REQUIRE(f.good());
    const auto put = [&f](const auto value, std::size_t size = 0) {
        f.write(reinterpret_cast<const char *>(&value),
                static_cast<std::streamsize>(size > 0 ? size : sizeof(value)));
    };
    f.write("RIFF", 4);
    put(36 + frames * bytes);
    f.write("WAVEfmt ", 8);
    put(std::uint32_t{ 16 });
    put(static_cast<std::uint16_t>(floats ? 3 : 1));
    put(std::uint16_t{ 1 });
    put(rate);
    put(rate * bytes);
    put(static_cast<std::uint16_t>(bytes));
    put(bits);
    f.write("data", 4);
    put(frames * bytes);
    for (std::uint32_t i = 0; i < frames; ++i) {
        const double s = 0.5 * std::sin(2 * std::numbers::pi * 440 * i / rate);
        if (bits == 8) put(static_cast<std::uint8_t>(128 + s * 127));
        if (bits == 24) put(static_cast<std::int32_t>(s * 8388607), 3);
        if (bits == 32) put(static_cast<float>(s));
        if (bits == 64) put(s);
    }
}

// Where there is no device at all these tests skip -- but the CI lint job
// sets RMP_REQUIRE_AUDIO_DEVICE=1, and there a skip is a failure: miniaudio's
// null backend is in the image, and a suite that quietly stops running is a
// gate that passes by not looking.
void skipped() {
    const char *must = std::getenv("RMP_REQUIRE_AUDIO_DEVICE");
    if (must != nullptr && std::string(must) == "1") {
        FAIL_CHECK(
            "no sound device, and RMP_REQUIRE_AUDIO_DEVICE=1 says there must be one");
    } else {
        MESSAGE("no sound device here, not even a null one: skipped");
    }
}

// The real device, silent, with a folder of tones as resources/. `ok` is
// false where there is no device, and every test then returns.
struct Device {
    fs::path dir;
    std::string saved_root;
    bool ok = false;

    Device() {
        std::random_device rd;
        dir = fs::temp_directory_path() / ("rmp_audio_device_" + std::to_string(rd()));
        fs::create_directories(dir);
        write_tone(dir / "short.wav", 0.08, 440);
        write_tone(dir / "jingle.wav", 0.2, 660);
        write_tone(dir / "long.wav", 1.0, 440);
        saved_root = rmp::assets::detail::resources_root();
        rmp::assets::detail::set_resources_root((dir.string() + "/").c_str());

        rmp::audio::detail::reset_for_tests(); // the real opener
        ok = rmp::audio::detail::ensure_device();
        if (!ok) {
            skipped();
            return;
        }
        SetMasterVolume(0.0f); // nothing reaches the speakers
        AttachAudioMixedProcessor(capture);
        warm_up();
        (void)take();
    }

    // A real backend can take longer than a play's 0.15 s to start its stream
    // the first time -- PulseAudio did, and the first case of the suite then
    // compared silence with silence and failed one run in a few. So the mixer
    // is woken first: one tone, waited for until it is heard (or two seconds,
    // and then the cases say what they hear).
    static void warm_up() {
        (void)take();
        rmp::audio::play("short", {});
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (std::chrono::steady_clock::now() < until) {
            wait(0.02);
            const std::scoped_lock hold(mixed.lock);
            if (mixed.energy.total() > 0) break;
        }
        wait(0.15); // and let it finish, so it is not in the first measurement
    }
    ~Device() {
        if (ok) DetachAudioMixedProcessor(capture);
        rmp::audio::detail::shutdown();
        rmp::detail::release_all();
        rmp::audio::detail::close_device();
        rmp::audio::detail::reset_for_tests();
        rmp::assets::detail::set_resources_root(saved_root.c_str());
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    Device(const Device &) = delete;
    Device &operator=(const Device &) = delete;
};

// The energy of one play of `name`, over its whole length.
Energy energy_of_play(std::string_view name, const rmp::audio::PlayOptions &options) {
    (void)take();
    rmp::audio::play(name, options);
    wait(0.15);
    return take();
}

} // namespace

TEST_SUITE("audio: device") {
    TEST_CASE("pan: -1 is left, 1 is right, and the default is the centre") {
        const Device device;
        if (!device.ok) return;
        const Energy centre = energy_of_play("short", {});
        const Energy left = energy_of_play("short", { .pan = -1.0f });
        const Energy right = energy_of_play("short", { .pan = 1.0f });
        REQUIRE(centre.total() > 0); // or everything below compares silence

        // raylib 5's 0.5-is-centre, fed to raylib 6, gave right/left = 6.2.
        CHECK(centre.right / centre.left == doctest::Approx(1.0).epsilon(0.1));
        CHECK(left.left > 20 * left.right);
        CHECK(right.right > 20 * right.left);
    }

    TEST_CASE("play() leaves the game's own rmp::Sound of the same file alone") {
        const Device device;
        if (!device.ok) return;
        const rmp::Sound mine = rmp::assets::load_sound("short.wav");
        REQUIRE(mine.valid());
        const ::Sound &raw = mine;

        (void)take();
        PlaySound(raw);
        wait(0.15);
        const Energy before = take();
        REQUIRE(before.total() > 0);

        // A quiet, high, hard-left play through rmp::audio...
        (void)energy_of_play("short", { .volume = 0.05f, .pitch = 2.0f, .pan = -1.0f });

        // ...and the game's sound plays exactly as it did.
        (void)take();
        PlaySound(raw);
        wait(0.15);
        const Energy after = take();
        CHECK(after.total() == doctest::Approx(before.total()).epsilon(0.1));
        CHECK(after.right / after.left ==
              doctest::Approx(before.right / before.left).epsilon(0.1));
    }

    TEST_CASE("a pitch raylib cannot make a sample rate of plays at its clamp") {
        // tests/property/audio_prop.cpp's counterexample. raylib sets a
        // voice's pitch as the device's rate divided by it, cast to an
        // unsigned int: a denormal pitch was an infinity there, which UBSan
        // stops in raudio.c, and a huge one a rate of 0 Hz.
        const Device device;
        if (!device.ok) return;
        for (const float pitch : { std::numeric_limits<float>::denorm_min(), 1e-30f,
                                   1e30f, std::numeric_limits<float>::max() }) {
            CAPTURE(pitch);
            CHECK(energy_of_play("short", { .pitch = pitch }).total() > 0);
        }
    }

    TEST_CASE(
        "a name with a NUL inside plays nothing, though a file is called its start") {
        // "short.wav\0x" was opened as the C string "short.wav" and played it
        // (tests/property/audio_prop.cpp). No file is called what the game
        // asked for, and that is said.
        const Device device;
        if (!device.ok) return;
        rmp::detail::reset_reports_for_tests();
        CHECK(energy_of_play(std::string("short.wav\0x", 11), {}).total() == 0);
        CHECK(energy_of_play(std::string("short\0", 6), {}).total() == 0);
        CHECK(rmp::detail::report_count() == 2);
        rmp::audio::music(std::string("long.wav\0", 9));
        CHECK_FALSE(rmp::audio::music_playing());
        CHECK(rmp::detail::report_count() == 3);
        rmp::detail::reset_reports_for_tests();
    }

    // fills: src/rmp/audio/audio.cpp <Voice, VOICES>
    TEST_CASE("past its four voices, a sound takes the one that has rung longest") {
        const Device device;
        if (!device.ok) return;
        const auto heard = [] {
            wait(0.05); // let the change reach the mixer
            (void)take();
            wait(0.05);
            return take().total();
        };
        const rmp::audio::PlayOptions silent{ .volume = 0.0f };
        rmp::audio::play("long", silent);
        rmp::audio::play("long"); // the one that is heard, and the second oldest
        rmp::audio::play("long", silent);
        rmp::audio::play("long", silent);
        CHECK(heard() > 0);
        rmp::audio::play("long", silent); // takes the oldest
        CHECK(heard() > 0);
        rmp::audio::play("long", silent); // and now it is this one's turn
        CHECK(heard() == 0);
    }

    TEST_CASE("the MASTER bus is the mixer's own volume, from the moment it opens") {
        rmp::audio::detail::reset_for_tests();
        rmp::audio::set_volume(rmp::audio::Bus::MASTER, 0.25f); // opens nothing
        if (!rmp::audio::detail::ensure_device()) {
            skipped();
            return;
        }
        CHECK(GetMasterVolume() == doctest::Approx(0.25f));
        rmp::audio::set_volume(rmp::audio::Bus::MASTER, 0.5f);
        CHECK(GetMasterVolume() == doctest::Approx(0.5f));
        rmp::audio::set_volume(rmp::audio::Bus::SFX, 0.75f);
        rmp::audio::set_volume(rmp::audio::Bus::MUSIC, 0.75f);
        CHECK(GetMasterVolume() == doctest::Approx(0.5f));
        rmp::audio::detail::shutdown();
        rmp::audio::detail::close_device();
        rmp::audio::detail::reset_for_tests();
    }

    TEST_CASE("the MUSIC bus scales the track that is already playing") {
        const Device device;
        if (!device.ok) return;
        rmp::audio::music("long", true);
        wait(0.05);
        (void)take();
        wait(0.1);
        const Energy loud = take();
        rmp::audio::set_volume(rmp::audio::Bus::MUSIC, 0.2f);
        wait(0.05); // let the change reach the mixer
        (void)take();
        wait(0.1);
        const Energy quiet = take();
        REQUIRE(loud.total() > 0);
        // It was at the .toml's 0.8: a quarter of the amplitude is a sixteenth
        // of the energy.
        CHECK(quiet.total() / loud.total() < 0.25);
        CHECK(quiet.total() > 0);
    }

    TEST_CASE("the SFX bus scales effects that are already ringing") {
        const Device device;
        if (!device.ok) return;
        rmp::audio::play("long",
                         { .volume = 0.5f }); // what is scaled, and not a full one
        wait(0.05);
        (void)take();
        wait(0.1);
        const Energy loud = take();
        rmp::audio::set_volume(rmp::audio::Bus::SFX, 0.25f);
        wait(0.03); // let the change reach the mixer
        (void)take();
        wait(0.1);
        const Energy quiet = take();
        REQUIRE(loud.total() > 0);
        // A quarter of the amplitude is a sixteenth of the energy.
        CHECK(quiet.total() / loud.total() < 0.12);
        CHECK(quiet.total() / loud.total() > 0.02);
    }

    TEST_CASE("a track played without looping plays again when asked for again") {
        const Device device;
        if (!device.ok) return;
        rmp::audio::music("jingle", false);
        CHECK(rmp::audio::music_playing());
        wait(0.6); // well past its end, stream buffers included
        CHECK_FALSE(rmp::audio::music_playing());
        rmp::audio::music("jingle", false); // the second game over
        CHECK(rmp::audio::music_playing());
        (void)take();
        wait(0.1);
        CHECK(take().total() > 0);
    }

    TEST_CASE("the same track while it plays is not a restart") {
        const Device device;
        if (!device.ok) return;
        rmp::audio::music("long", true);
        wait(0.2);
        const float before = rmp::audio::detail::music_time();
        REQUIRE(before > 0.1f);
        rmp::audio::music("long", true); // the scene re-entered
        CHECK(rmp::audio::music_playing());
        CHECK(rmp::audio::detail::music_time() >= before); // not back at 0
    }

    TEST_CASE("asked for again without looping, a song that is playing ends") {
        const Device device;
        if (!device.ok) return;
        rmp::audio::music("jingle", true);
        rmp::audio::music("jingle", false);
        CHECK(rmp::audio::music_playing());
        wait(0.6); // well past its end, stream buffers included
        CHECK_FALSE(rmp::audio::music_playing());
    }

    TEST_CASE("the song called nothing is no song") {
        const Device device;
        if (!device.ok) return;
        rmp::audio::music("long", true);
        CHECK(rmp::audio::music_playing());
        rmp::audio::music("");
        CHECK_FALSE(rmp::audio::music_playing());
    }

    TEST_CASE("pause_all() silences what rings, and resume_all() brings back only that") {
        // [window] pause_unfocused: a window without focus is a quiet one.
        const Device device;
        if (!device.ok) return;
        rmp::audio::music("long", true);
        rmp::audio::play("long", { .volume = 1.0f });
        wait(0.05);
        (void)take();
        wait(0.1);
        REQUIRE(take().total() > 0);
        rmp::audio::detail::pause_all();
        rmp::audio::detail::pause_all(); // twice is once
        CHECK(rmp::audio::detail::paused_all());
        CHECK_FALSE(rmp::audio::music_playing());
        wait(0.05); // what the mixer already had
        (void)take();
        wait(0.1);
        CHECK(take().total() == 0);
        const float held = rmp::audio::detail::music_time();
        rmp::audio::detail::resume_all();
        rmp::audio::detail::resume_all();
        CHECK_FALSE(rmp::audio::detail::paused_all());
        CHECK(rmp::audio::music_playing());
        CHECK(rmp::audio::detail::music_time() >= held); // from where it stood
        wait(0.05);
        (void)take();
        wait(0.1);
        CHECK(take().total() > 0);
    }

    TEST_CASE("an effect that waits comes back at the volume the bus has then") {
        // Issue #157. The bus was given to the voices that were playing, and one that
        // pause_all() holds is not playing to raylib: the player muted the effects in
        // the pause menu, and heard the rest of this one on the way out of it.
        const Device device;
        if (!device.ok) return;
        const auto rest_of_it = [](float before, float after) {
            rmp::audio::set_volume(rmp::audio::Bus::SFX, before);
            rmp::audio::play("long", { .volume = 1.0f });
            wait(0.05);
            rmp::audio::detail::pause_all();
            rmp::audio::set_volume(rmp::audio::Bus::SFX, after);
            wait(0.05); // what the mixer already had
            (void)take();
            wait(0.05);
            CHECK(take().total() == 0);
            rmp::audio::detail::resume_all();
            wait(0.03);
            (void)take();
            wait(0.1);
            const double heard = take().total();
            rmp::audio::detail::shutdown(); // and the next one starts from silence
            wait(0.05);
            return heard;
        };
        CHECK(rest_of_it(1, 0) == 0);
        CHECK(rest_of_it(0, 1) > 0);
    }

    TEST_CASE("an effect that waits is not taken for one that is over") {
        // The voice it is on looked free, and the next play of the sound took it: what
        // the game had been playing when it was paused never came back.
        const Device device;
        if (!device.ok) return;
        const auto after_a_pause = [](bool rings_already) {
            if (rings_already) rmp::audio::play("long", { .volume = 1.0f });
            wait(0.05);
            rmp::audio::detail::pause_all();
            rmp::audio::play("long", { .volume = 0.1f });
            rmp::audio::detail::resume_all();
            wait(0.05);
            (void)take();
            wait(0.1);
            const double heard = take().total();
            rmp::audio::detail::shutdown();
            wait(0.05);
            return heard;
        };
        const double alone = after_a_pause(false);
        const double both = after_a_pause(true);
        REQUIRE(alone > 0);
        CHECK(both > alone * 20); // a hundred times the energy, if it is there
    }

    TEST_CASE("what is asked for while everything is paused is heard after") {
        // Issue #191. A scene that comes while the window has no focus asks for its
        // music and plays its first sound: both were heard, in a game that was paused.
        const Device device;
        if (!device.ok) return;
        const auto quiet = [] {
            wait(0.05); // what the mixer already had
            (void)take();
            wait(0.1);
            return take().total() == 0;
        };
        for (const bool music : { true, false }) {
            CAPTURE(music);
            rmp::audio::detail::pause_all();
            if (music) {
                rmp::audio::music("long", true);
            } else {
                for (int i = 0; i < 6; ++i) rmp::audio::play("long"); // more than voices
            }
            CHECK_FALSE(rmp::audio::music_playing());
            CHECK(quiet());
            CHECK(rmp::audio::detail::music_time() == 0);
            rmp::audio::detail::resume_all();
            CHECK(rmp::audio::music_playing() == music);
            CHECK_FALSE(quiet());
            // And a pause after that is one like any other.
            rmp::audio::detail::pause_all();
            CHECK(quiet());
            rmp::audio::detail::resume_all();
            CHECK_FALSE(quiet());
            rmp::audio::detail::shutdown();
            CHECK(quiet());
        }
    }

    TEST_CASE("a song that is paused and asked for again goes on from where it was") {
        const Device device;
        if (!device.ok) return;
        rmp::audio::music("long", true);
        wait(0.3);
        rmp::audio::detail::pause_all();
        const float held = rmp::audio::detail::music_time();
        REQUIRE(held > 0.1f);
        rmp::audio::music("long", true); // the next level asks for the same one
        rmp::audio::music("long", true);
        wait(0.05);
        CHECK_FALSE(rmp::audio::music_playing());
        CHECK(rmp::audio::detail::music_time() == held);
        rmp::audio::detail::resume_all();
        CHECK(rmp::audio::music_playing());
        CHECK(rmp::audio::detail::music_time() >= held);
    }

    TEST_CASE("one that was over when everything was paused starts again after") {
        const Device device;
        if (!device.ok) return;
        rmp::audio::music("jingle", false);
        wait(0.6);
        REQUIRE_FALSE(rmp::audio::music_playing());
        rmp::audio::detail::pause_all();
        rmp::audio::music("jingle", false);
        rmp::audio::music("jingle", false);
        CHECK_FALSE(rmp::audio::music_playing());
        rmp::audio::detail::resume_all();
        CHECK(rmp::audio::music_playing());
    }

    TEST_CASE("the last thing asked for while paused is what there is after") {
        const Device device;
        if (!device.ok) return;
        rmp::audio::detail::pause_all();
        rmp::audio::music("long", true);
        rmp::audio::stop_music();
        rmp::audio::detail::resume_all();
        CHECK_FALSE(rmp::audio::music_playing());
        rmp::audio::detail::pause_all();
        rmp::audio::music("long", true);
        rmp::audio::music("jingle", false);
        rmp::audio::detail::resume_all();
        CHECK(rmp::audio::music_playing());
        wait(0.6);
        CHECK_FALSE(rmp::audio::music_playing()); // the jingle, once
    }

    TEST_CASE("an effect that waits to start does it at the volume of then") {
        const Device device;
        if (!device.ok) return;
        rmp::audio::detail::pause_all();
        rmp::audio::play("long");
        rmp::audio::set_volume(rmp::audio::Bus::SFX, 0);
        rmp::audio::detail::resume_all();
        wait(0.05);
        (void)take();
        wait(0.1);
        CHECK(take().total() == 0);
    }

    TEST_CASE("pause_all() with nothing playing resumes nothing") {
        const Device device;
        if (!device.ok) return;
        wait(0.2); // warm_up()'s tone is over
        rmp::audio::detail::pause_all();
        rmp::audio::detail::resume_all();
        CHECK_FALSE(rmp::audio::music_playing());
        (void)take();
        wait(0.1);
        CHECK(take().total() == 0);
    }

    TEST_CASE("a device the game opened itself is the game's to close") {
        rmp::audio::detail::reset_for_tests();
        InitAudioDevice();
        if (!IsAudioDeviceReady()) {
            skipped();
            return;
        }
        CHECK(rmp::audio::detail::ensure_device());
        CHECK_FALSE(rmp::audio::detail::opened_by_us());
        rmp::audio::detail::shutdown();
        rmp::audio::detail::close_device();
        CHECK(IsAudioDeviceReady()); // still open: not ours to close
        CloseAudioDevice();
        rmp::audio::detail::reset_for_tests();
    }

    // A sound or a song that is THERE and does not decode is a failed load,
    // the way a missing one is: the CI boot gate reads assets_failed, and a
    // corrupt .wav left a silent game and a green boot. The files are
    // tests/fixtures/corrupt/'s; see the end of tests/assets_test.cpp.
    TEST_CASE("a sound that does not decode is a failed load") {
        const Device device;
        if (!device.ok) return;
        rmp::assets::detail::set_resources_root(RMP_TEST_FIXTURES "corrupt/");
        const int requested = rmp::assets::requested_loads();
        const int failed = rmp::assets::failed_loads();
        CHECK_FALSE(rmp::assets::load_sound("broken.wav").valid());
        CHECK(rmp::assets::requested_loads() == requested + 1);
        CHECK(rmp::assets::failed_loads() == failed + 1);
    }

    TEST_CASE("music that does not decode is a failed load, and is not asked for again") {
        const Device device;
        if (!device.ok) return;
        rmp::assets::detail::set_resources_root(RMP_TEST_FIXTURES "corrupt/");
        const int failed = rmp::assets::failed_loads();
        rmp::audio::music("broken.ogg");
        CHECK_FALSE(rmp::audio::music_playing());
        CHECK(rmp::assets::failed_loads() == failed + 1);
        rmp::audio::music("broken.ogg"); // remembered as missing: no second count
        CHECK(rmp::assets::failed_loads() == failed + 1);
    }

    TEST_CASE("what does not decode is said with the formats the game was made to read") {
        const Device device;
        if (!device.ok) return;
        rmp::assets::detail::set_resources_root(RMP_TEST_FIXTURES "corrupt/");
        rmp::detail::reset_reports_for_tests();
        std::vector<std::string> said;
        rmp::detail::set_report_sink(
            [&](std::string_view report) { said.emplace_back(report); });
        rmp::audio::play("broken.wav");
        rmp::audio::music("broken.ogg");
        rmp::detail::set_report_sink({});
        REQUIRE(said.size() == 3); // the sound's by the loader, and by who asked for it
        for (const std::string &report : said) {
            CHECK(report.ends_with("([raylib.formats] audio: " RMP_FORMATS_AUDIO ")"));
        }
    }

    TEST_CASE("a song in a WAV of any sample is heard, as loud as the same of 16 bits") {
        const Device device;
        if (!device.ok) return;
        const auto heard = [](std::string_view name) {
            rmp::audio::music(name);
            wait(0.15);
            (void)take();
            wait(0.15);
            const double loudness = take().loudness();
            rmp::audio::stop_music();
            return loudness;
        };
        const double sixteen = heard("long");
        REQUIRE(sixteen > 0);
        // One of 64 was written past the end of its buffer, and one of 8 never read.
        for (const auto &[bits, floats] :
             { std::pair{ 8, false }, { 24, false }, { 32, true }, { 64, true } }) {
            CAPTURE(bits);
            write_tone_of(device.dir / (std::to_string(bits) + ".wav"),
                          static_cast<std::uint16_t>(bits), floats, 1.0);
            const double other = heard(std::to_string(bits));
            CHECK(other > sixteen * 0.8);
            CHECK(other < sixteen * 1.25);
        }
    }

    // As an MP3 of 48 kHz in stereo is, once decoded: a converter with nothing to do.
    TEST_CASE("a sound that is as the device wants it already is taken") {
        const Device device;
        if (!device.ok) return;
        std::vector<float> samples(960, 0.25f);
        const ::Sound sound = LoadSoundFromWave({ .frameCount = 480,
                                                  .sampleRate = 48000,
                                                  .sampleSize = 32,
                                                  .channels = 2,
                                                  .data = samples.data() });
        CHECK(sound.stream.buffer != nullptr);
        CHECK(sound.frameCount == 480);
        UnloadSound(sound);
    }

    TEST_CASE("a song in a QOA goes back to its start, and never past its end") {
        const Device device;
        if (!device.ok) return;
        fs::copy_file(RMP_TEST_FIXTURES "decoders/short.qoa", device.dir / "again.qoa");
        rmp::audio::music("again"); // 5100 samples of 8000 a second: again and again
        wait(0.7); // past its end once
        (void)take();
        wait(0.2);
        CHECK(take().total() > 0);
        rmp::audio::stop_music();
    }

    TEST_CASE("a song with nothing in it is silence, and the game goes on") {
        const Device device;
        if (!device.ok) return;
        write_tone_of(device.dir / "empty.wav", 32, true, 0);
        rmp::audio::music("empty");
        wait(0.05); // raylib asked it for a sample until it had one: for ever
        (void)take();
        wait(0.05);
        CHECK(take().total() == 0);
        rmp::audio::stop_music();
    }

    // LeakSanitizer says what is left when the program ends: the stream's samples, and the
    // song's decoder.
    TEST_CASE("a song asked for after the game closed the device leaves nothing behind") {
        const Device device;
        if (!device.ok) return;
        DetachAudioMixedProcessor(capture);
        CloseAudioDevice();
        const int failed = rmp::assets::failed_loads();
        rmp::audio::music("long");
        CHECK_FALSE(rmp::audio::music_playing());
        CHECK(rmp::assets::failed_loads() == failed + 1);
    }

    TEST_CASE("a device the framework opened, the framework closes") {
        rmp::audio::detail::reset_for_tests();
        if (!rmp::audio::detail::ensure_device()) {
            skipped();
            return;
        }
        CHECK(rmp::audio::detail::opened_by_us());
        rmp::audio::detail::shutdown();
        rmp::audio::detail::close_device();
        CHECK_FALSE(IsAudioDeviceReady());
        rmp::audio::detail::reset_for_tests();
    }
}
