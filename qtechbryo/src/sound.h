#pragma once

#include <QObject>
#include <vector>

struct pw_stream;
struct pw_thread_loop;

// Plays the app's two sounds on PipeWire. They are synthesized, so there are no
// sound files to ship.
class Sound : public QObject {
    Q_OBJECT

public:
    enum Clip { Pong, BadaBoom };

    explicit Sound(double volume, QObject *parent = nullptr);
    ~Sound() override;

    bool available() const { return m_stream; }
    void play(Clip clip);

    static std::vector<float> render(Clip clip);

private:
    static void process(void *self);
    void fill();
    void pause();

    const float m_volume;
    std::vector<float> m_clips[2];
    pw_thread_loop *m_loop = nullptr;
    pw_stream *m_stream = nullptr;

    // Guarded by the lock of the PipeWire thread loop.
    int m_playing = -1;
    size_t m_position = 0;
    bool m_stopping = false;
};
