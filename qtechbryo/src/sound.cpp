#include "sound.h"

#include <QRandomGenerator>
#include <algorithm>
#include <cmath>
#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>

namespace {

constexpr int Rate = 48000;
constexpr double Turn = 2 * 3.14159265358979323846;

double drum(double t, double frequency, double decay) {
    if (t < 0)
        return 0;
    // The pitch falls as the skin settles, after a click from the stick.
    const double phase = frequency * t + frequency * .06 * (1 - std::exp(-t * 30));
    const double click = (QRandomGenerator::global()->generateDouble() * 2 - 1) * std::exp(-t * 90) * .5;
    return std::sin(Turn * phase) * std::exp(-t * decay) + click;
}

double brass(double t, double frequency) {
    if (t < 0)
        return 0;
    double v = 0;
    for (int h = 1; h <= 8; ++h)
        v += std::sin(Turn * frequency * h * t) / h * std::exp(-t * h * .5);
    return v * std::min(t / .03, 1.0) * std::exp(-t * 2.2);
}

} // namespace

std::vector<float> Sound::render(Clip clip) {
    std::vector<float> samples(clip == Pong ? Rate * 35 / 100 : Rate * 16 / 10);
    for (size_t i = 0; i < samples.size(); ++i) {
        const double t = double(i) / Rate;
        if (clip == Pong) {
            samples[i] = float(.5 * std::min(t / .004, 1.0) * std::exp(-t * 14) * std::sin(Turn * 1175 * t));
            continue;
        }
        const double boom = t - .32;
        const double v = drum(t, 110, 14) * .7 + drum(t - .14, 98, 14) * .8 + drum(boom, 52, 3.5) * 1.4
                       + (brass(boom, 293.66) + brass(boom, 369.99) + brass(boom, 440) + brass(boom, 587.33)) * .22;
        samples[i] = float(std::tanh(v) * .9 * std::min((1.6 - t) / .2, 1.0));
    }
    return samples;
}

Sound::Sound(double volume, QObject *parent)
    : QObject(parent), m_volume(float(volume)), m_clips{render(Pong), render(BadaBoom)} {
    static const pw_stream_events events = [] {
        pw_stream_events e{};
        e.version = PW_VERSION_STREAM_EVENTS;
        e.process = &Sound::process;
        return e;
    }();

    pw_init(nullptr, nullptr);
    m_loop = pw_thread_loop_new("qtechbryo-sound", nullptr);
    if (!m_loop || pw_thread_loop_start(m_loop) != 0)
        return;

    uint8_t buffer[1024];
    spa_pod_builder builder;
    spa_pod_builder_init(&builder, buffer, sizeof(buffer));
    spa_audio_info_raw info{};
    info.format = SPA_AUDIO_FORMAT_F32;
    info.rate = Rate;
    info.channels = 1;
    info.position[0] = SPA_AUDIO_CHANNEL_MONO;
    const spa_pod *params[] = {spa_format_audio_raw_build(&builder, SPA_PARAM_EnumFormat, &info)};

    pw_thread_loop_lock(m_loop);
    m_stream = pw_stream_new_simple(pw_thread_loop_get_loop(m_loop), "qtechbryo",
                                    pw_properties_new(PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CATEGORY, "Playback",
                                                      PW_KEY_MEDIA_ROLE, "Notification", PW_KEY_APP_NAME, "Qtechbryo",
                                                      nullptr),
                                    &events, this);
    const auto flags = pw_stream_flags(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS
                                       | PW_STREAM_FLAG_INACTIVE);
    if (m_stream && pw_stream_connect(m_stream, PW_DIRECTION_OUTPUT, PW_ID_ANY, flags, params, 1) < 0) {
        pw_stream_destroy(m_stream);
        m_stream = nullptr;
    }
    pw_thread_loop_unlock(m_loop);
}

Sound::~Sound() {
    if (m_loop)
        pw_thread_loop_stop(m_loop);
    if (m_stream)
        pw_stream_destroy(m_stream);
    if (m_loop)
        pw_thread_loop_destroy(m_loop);
}

void Sound::play(Clip clip) {
    if (!m_stream)
        return;
    pw_thread_loop_lock(m_loop);
    // A plain ping doesn't cut off the big one.
    if (clip != Pong || m_playing != BadaBoom) {
        m_playing = clip;
        m_position = 0;
        m_stopping = false;
        pw_stream_set_active(m_stream, true);
    }
    pw_thread_loop_unlock(m_loop);
}

// A paused stream lets the sound card go back to sleep.
void Sound::pause() {
    pw_thread_loop_lock(m_loop);
    if (m_stopping) {
        m_stopping = false;
        pw_stream_set_active(m_stream, false);
    }
    pw_thread_loop_unlock(m_loop);
}

void Sound::process(void *self) {
    static_cast<Sound *>(self)->fill();
}

// Runs on the PipeWire thread, which holds the loop's lock meanwhile.
void Sound::fill() {
    pw_buffer *buffer = pw_stream_dequeue_buffer(m_stream);
    if (!buffer)
        return;
    spa_data &data = buffer->buffer->datas[0];
    auto *out = static_cast<float *>(data.data);
    if (out) {
        size_t frames = data.maxsize / sizeof(float);
        if (buffer->requested)
            frames = std::min(frames, size_t(buffer->requested));
        for (size_t i = 0; i < frames; ++i, ++m_position)
            out[i] = m_playing >= 0 && m_position < m_clips[m_playing].size()
                         ? m_clips[m_playing][m_position] * m_volume : 0;
        data.chunk->offset = 0;
        data.chunk->stride = sizeof(float);
        data.chunk->size = uint32_t(frames * sizeof(float));
    }
    pw_stream_queue_buffer(m_stream, buffer);

    // A little silence at the end makes sure the clip was heard in full.
    if (m_playing >= 0 && m_position > m_clips[m_playing].size() + Rate / 4) {
        m_playing = -1;
        m_stopping = true;
        QMetaObject::invokeMethod(this, [this] { pause(); }, Qt::QueuedConnection);
    }
}
