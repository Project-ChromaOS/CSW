// Host audio daemon for ChromaOS Subsystem for Windows (csw-sound / pntsound).
// Mixes all Windows WASAPI/Wave streams in the shared memory ring (fd 3) to
// PipeWire/PulseAudio on ChromaOS Linux (via dlopen libpulse-simple.so.0, zero extra
// -devel headers required) or AAudio on Android.
//
// POCKETNT_SOUND=file.wav writes what would be heard into a WAV file instead.
#ifdef __ANDROID__
#include <aaudio/AAudio.h>
#else
#include <dlfcn.h>
#endif
#include <errno.h>
#include <linux/futex.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <thread>

#include "../common/sound.hpp"

namespace {

using namespace sound;

Shared* g_shared;
std::atomic<bool> g_failed{false};

long futex(std::atomic<uint32_t>& w, int op, uint32_t val, const timespec* ts = nullptr) {
    return syscall(SYS_futex, reinterpret_cast<uint32_t*>(&w), op, val, ts, nullptr, 0);
}

void ticked() {
    g_shared->tick.fetch_add(1);
    futex(g_shared->tick, FUTEX_WAKE, 0x7FFFFFFF);
}

float value(const std::atomic<uint32_t>& bits) { return std::bit_cast<float>(bits.load(std::memory_order_relaxed)); }

void mix(Frame* out, uint32_t n) {
    memset(out, 0, n * sizeof(Frame));
    for (uint32_t i = 0; i < kStreams; ++i) {
        Stream& s = g_shared->streams[i];
        if (!s.pid || !s.running || s.recording) continue;
        uint64_t at = s.read, there = s.written;
        uint32_t k = there > at ? static_cast<uint32_t>(std::min<uint64_t>(n, there - at)) : 0;
        const Frame* ring = sound::ring(g_shared, i);
        float left = value(s.gain[0]), right = value(s.gain[1]), peak[2] = {};
        for (uint32_t j = 0; j < k; ++j) {
            const Frame& f = ring[(at + j) % kRingFrames];
            peak[0] = std::max(peak[0], fabsf(f.left));
            peak[1] = std::max(peak[1], fabsf(f.right));
            out[j].left += f.left * left;
            out[j].right += f.right * right;
        }
        for (int c = 0; c < 2; ++c) s.peak[c] = std::bit_cast<uint32_t>(peak[c]);
        s.read.compare_exchange_strong(at, at + k);
    }
    float gain = g_shared->mute ? 0 : value(g_shared->gain), peak[2] = {};
    for (uint32_t j = 0; j < n; ++j) {
        out[j].left = std::clamp(out[j].left * gain, -1.0f, 1.0f);
        out[j].right = std::clamp(out[j].right * gain, -1.0f, 1.0f);
        peak[0] = std::max(peak[0], fabsf(out[j].left));
        peak[1] = std::max(peak[1], fabsf(out[j].right));
    }
    for (int c = 0; c < 2; ++c) g_shared->peak[c] = std::bit_cast<uint32_t>(peak[c]);
}

void record(const float* mono, uint32_t n) {
    for (uint32_t i = 0; i < kStreams; ++i) {
        Stream& s = g_shared->streams[i];
        if (!s.pid || !s.running || !s.recording) continue;
        uint64_t at = s.written;
        Frame* ring = sound::ring(g_shared, i);
        float gain = value(s.gain[0]), peak = 0;
        uint32_t k = static_cast<uint32_t>(std::min<uint64_t>(n, kRingFrames - std::min<uint64_t>(at - s.read, kRingFrames)));
        for (uint32_t j = 0; j < k; ++j) {
            float v = mono ? mono[j] * gain : 0;
            peak = std::max(peak, fabsf(v));
            ring[(at + j) % kRingFrames] = {v, v};
        }
        for (int c = 0; c < 2; ++c) s.peak[c] = std::bit_cast<uint32_t>(peak);
        s.written = at + k;
    }
}

#ifdef __ANDROID__

aaudio_data_callback_result_t play_callback(AAudioStream*, void*, void* data, int32_t n) {
    mix(static_cast<Frame*>(data), static_cast<uint32_t>(n));
    ticked();
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

aaudio_data_callback_result_t record_callback(AAudioStream*, void*, void* data, int32_t n) {
    record(static_cast<const float*>(data), static_cast<uint32_t>(n));
    ticked();
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

void error_callback(AAudioStream*, void*, aaudio_result_t) {
    g_failed = true;
    g_shared->wake.fetch_add(1);
    futex(g_shared->wake, FUTEX_WAKE, 1);
}

using AudioHandle = AAudioStream*;

AudioHandle try_stream(bool recording, bool low_latency) {
    AAudioStreamBuilder* b = nullptr;
    if (AAudio_createStreamBuilder(&b) != AAUDIO_OK) return nullptr;
    AAudioStreamBuilder_setDirection(b, recording ? AAUDIO_DIRECTION_INPUT : AAUDIO_DIRECTION_OUTPUT);
    AAudioStreamBuilder_setSampleRate(b, kRate);
    AAudioStreamBuilder_setChannelCount(b, recording ? 1 : 2);
    AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_FLOAT);
    AAudioStreamBuilder_setSharingMode(b, AAUDIO_SHARING_MODE_SHARED);
    if (low_latency) AAudioStreamBuilder_setPerformanceMode(b, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    AAudioStreamBuilder_setFramesPerDataCallback(b, kPeriod);
    AAudioStreamBuilder_setDataCallback(b, recording ? record_callback : play_callback, nullptr);
    AAudioStreamBuilder_setErrorCallback(b, error_callback, nullptr);
    if (!recording) {
        AAudioStreamBuilder_setUsage(b, AAUDIO_USAGE_MEDIA);
        AAudioStreamBuilder_setContentType(b, AAUDIO_CONTENT_TYPE_MUSIC);
    }
    AAudioStream* s = nullptr;
    aaudio_result_t r = AAudioStreamBuilder_openStream(b, &s);
    AAudioStreamBuilder_delete(b);
    if (r == AAUDIO_OK) r = AAudioStream_requestStart(s);
    if (r != AAUDIO_OK) {
        if (s) AAudioStream_close(s);
        return nullptr;
    }
    if (!recording) {
        AAudioStream_setBufferSizeInFrames(s, std::max(AAudioStream_getFramesPerBurst(s) * 2, static_cast<int32_t>(kPeriod * 2)));
        g_shared->latency = AAudioStream_getBufferSizeInFrames(s) + kPeriod;
    }
    return s;
}

AudioHandle open_stream(bool recording) {
    if (auto* stream = try_stream(recording, true)) return stream;
    return try_stream(recording, false);
}

void close_stream(AudioHandle& s) {
    if (!s) return;
    AAudioStream_requestStop(s);
    AAudioStream_close(s);
    s = nullptr;
}

#else  // ChromaOS / Desktop Linux PipeWire-PulseAudio backend via dlopen

struct pa_simple;
struct pa_sample_spec {
    int format;
    uint32_t rate;
    uint8_t channels;
};
struct pa_buffer_attr {
    uint32_t maxlength;
    uint32_t tlength;
    uint32_t prebuf;
    uint32_t minreq;
    uint32_t fragsize;
};

constexpr int PA_STREAM_PLAYBACK = 1;
constexpr int PA_STREAM_RECORD = 2;
constexpr int PA_SAMPLE_FLOAT32LE = 5;

struct PulseApi {
    void* lib = nullptr;
    pa_simple* (*simple_new)(const char*, const char*, int, const char*, const char*,
                             const pa_sample_spec*, const void*, const pa_buffer_attr*, int*) = nullptr;
    int (*simple_write)(pa_simple*, const void*, size_t, int*) = nullptr;
    int (*simple_read)(pa_simple*, void*, size_t, int*) = nullptr;
    void (*simple_free)(pa_simple*) = nullptr;
    bool load() {
        if (simple_new) return true;
        for (const char* name : {"libpulse-simple.so.0", "libpulse-simple.so"}) {
            lib = dlopen(name, RTLD_NOW | RTLD_LOCAL);
            if (lib) break;
        }
        if (!lib) return false;
        simple_new = reinterpret_cast<decltype(simple_new)>(dlsym(lib, "pa_simple_new"));
        simple_write = reinterpret_cast<decltype(simple_write)>(dlsym(lib, "pa_simple_write"));
        simple_read = reinterpret_cast<decltype(simple_read)>(dlsym(lib, "pa_simple_read"));
        simple_free = reinterpret_cast<decltype(simple_free)>(dlsym(lib, "pa_simple_free"));
        return simple_new && simple_write && simple_read && simple_free;
    }
} g_pa;

struct LinuxAudioStream {
    pa_simple* pa = nullptr;
    bool recording = false;
    std::atomic<bool> stop{false};
    std::thread worker;
};

using AudioHandle = LinuxAudioStream*;

AudioHandle open_stream(bool recording) {
    if (!g_pa.load()) return nullptr;
    pa_sample_spec ss{PA_SAMPLE_FLOAT32LE, kRate, static_cast<uint8_t>(recording ? 1 : 2)};
    uint32_t period_bytes = kPeriod * sizeof(float) * ss.channels;
    pa_buffer_attr attr{
        period_bytes * 4,
        recording ? static_cast<uint32_t>(-1) : period_bytes * 2,
        static_cast<uint32_t>(-1),
        period_bytes,
        recording ? period_bytes : static_cast<uint32_t>(-1),
    };
    int err = 0;
    pa_simple* pa = g_pa.simple_new(nullptr, "ChromaOS Windows Subsystem",
                                    recording ? PA_STREAM_RECORD : PA_STREAM_PLAYBACK,
                                    nullptr, recording ? "Windows Microphone" : "Windows Audio",
                                    &ss, nullptr, &attr, &err);
    if (!pa) {
        fprintf(stderr, "[csw-sound] pa_simple_new(%s) failed: %d\n", recording ? "record" : "playback", err);
        return nullptr;
    }
    auto* st = new LinuxAudioStream{pa, recording, false, {}};
    if (!recording) g_shared->latency = kPeriod * 3;
    st->worker = std::thread([st]() {
        if (!st->recording) {
            Frame buf[kPeriod];
            while (!st->stop.load(std::memory_order_relaxed)) {
                mix(buf, kPeriod);
                ticked();
                int e = 0;
                if (g_pa.simple_write(st->pa, buf, sizeof buf, &e) < 0) {
                    g_failed = true;
                    g_shared->wake.fetch_add(1);
                    futex(g_shared->wake, FUTEX_WAKE, 1);
                    break;
                }
            }
        } else {
            float buf[kPeriod];
            while (!st->stop.load(std::memory_order_relaxed)) {
                int e = 0;
                if (g_pa.simple_read(st->pa, buf, sizeof buf, &e) < 0) {
                    g_failed = true;
                    g_shared->wake.fetch_add(1);
                    futex(g_shared->wake, FUTEX_WAKE, 1);
                    break;
                }
                record(buf, kPeriod);
                ticked();
            }
        }
    });
    return st;
}

void close_stream(AudioHandle& s) {
    if (!s) return;
    s->stop.store(true, std::memory_order_relaxed);
    if (s->worker.joinable()) s->worker.join();
    if (s->pa) g_pa.simple_free(s->pa);
    delete s;
    s = nullptr;
}

#endif

uint64_t now_ns() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000000000ull + t.tv_nsec;
}

struct Wav {
    FILE* f = nullptr;
    uint32_t bytes = 0;
    explicit Wav(const char* path) : f(path ? fopen(path, "wb") : nullptr) { header(); }
    void header() {
        if (!f) return;
        struct {
            char riff[4] = {'R', 'I', 'F', 'F'};
            uint32_t size;
            char wave[8] = {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '};
            uint32_t fmt = 16;
            uint16_t tag = 1, channels = 2;
            uint32_t rate = kRate, per_second = kRate * 4;
            uint16_t align = 4, bits = 16;
            char data[4] = {'d', 'a', 't', 'a'};
            uint32_t length;
        } h;
        h.size = 36 + bytes;
        h.length = bytes;
        fseek(f, 0, SEEK_SET);
        fwrite(&h, sizeof h, 1, f);
        fseek(f, 0, SEEK_END);
        fflush(f);
    }
    void add(const Frame* p, uint32_t n) {
        for (uint32_t i = 0; f && i < n; ++i) {
            int16_t v[2] = {static_cast<int16_t>(p[i].left * 32767), static_cast<int16_t>(p[i].right * 32767)};
            bytes += static_cast<uint32_t>(fwrite(v, 1, 4, f));
        }
    }
};

}  // namespace

int main() {
    void* p = mmap(nullptr, kSize, PROT_READ | PROT_WRITE, MAP_SHARED, 3, 0);
    if (p == MAP_FAILED) return 1;
    g_shared = static_cast<Shared*>(p);
    signal(SIGPIPE, SIG_IGN);
    const char* file = getenv("POCKETNT_SOUND");
    Wav wav(file);
    g_shared->latency = 0;
    g_shared->wanted = 0;
    g_shared->alive = 1;
    AudioHandle out = nullptr, in = nullptr;
    uint64_t last_out = now_ns(), last_in = 0, last_look = 0, clock_at = now_ns(), retry_out = 0, retry_in = 0;
    for (;;) {
        uint32_t seen = g_shared->wake;
        uint64_t now = now_ns();
        bool plays = false, records = false;
        for (Stream& s : g_shared->streams) {
            uint32_t pid = s.pid;
            if (!pid) continue;
            if (now - last_look > 1000000000ull && kill(static_cast<pid_t>(pid), 0) != 0 && errno == ESRCH) {
                s.running = 0;
                s.pid.compare_exchange_strong(pid, 0);
                continue;
            }
            if (s.running) (s.recording ? records : plays) = true;
        }
        if (now - last_look > 1000000000ull) last_look = now;
        if (plays) last_out = now;
        if (records) last_in = now;
        if (g_failed.exchange(false)) close_stream(out), close_stream(in);
        if (out && now - last_out > 3000000000ull) close_stream(out);
        if (in && now - last_in > 3000000000ull) close_stream(in);
        if (!file && plays && !out && now >= retry_out && !(out = open_stream(false))) retry_out = now + 2000000000ull;
        if (!file && records && !in && now >= retry_in && !(in = open_stream(true))) retry_in = now + 2000000000ull;
        if (!plays && !records && now - std::max(last_out, last_in) > 10000000000ull) {
            wav.header();
            g_shared->alive = 0;
            bool runs = false;
            for (Stream& s : g_shared->streams) runs |= s.pid && s.running;
            if (!runs) return 0;
            g_shared->alive = 1;
        }
        bool pace_out = plays && !out, pace_in = records && !in;
        if (pace_out || pace_in) {
            if (now > clock_at + 200000000ull) clock_at = now;
            while (clock_at <= now) {
                clock_at += uint64_t(kPeriod) * 1000000000 / kRate;
                Frame period[kPeriod];
                if (pace_out) mix(period, kPeriod), wav.add(period, kPeriod);
                if (pace_in) record(nullptr, kPeriod);
                ticked();
            }
            if (file) wav.header();
            timespec ts{0, static_cast<long>(clock_at - now_ns() < 20000000 ? clock_at - now_ns() : 1000000)};
            futex(g_shared->wake, FUTEX_WAIT, seen, &ts);
            continue;
        }
        timespec ts{0, 250000000};
        futex(g_shared->wake, FUTEX_WAIT, seen, &ts);
    }
}
