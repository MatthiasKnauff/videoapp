#include "audioplayer.h"
#include <QAudioFormat>
#include <QMediaDevices>
#include <algorithm>

namespace va::app {

AudioPlayer::AudioPlayer(QObject* parent)
    : QObject(parent)
{
    QAudioFormat fmt;
    fmt.setSampleRate(kRate);
    fmt.setChannelCount(2);
    fmt.setSampleFormat(QAudioFormat::Float);
    QAudioDevice dev = QMediaDevices::defaultAudioOutput();
    if (!dev.isNull() && dev.isFormatSupported(fmt)) {
        sink_ = std::make_unique<QAudioSink>(dev, fmt);
        sink_->setBufferSize(kRate * 2 * 4 / 4); // 0,25 s
        available_ = true;
    }
    timer_.setInterval(40);
    connect(&timer_, &QTimer::timeout, this, &AudioPlayer::feed);
}

AudioPlayer::~AudioPlayer()
{
    stop();
}

void AudioPlayer::setVolume(double v)
{
    volume_ = std::clamp(v, 0.0, 1.0);
    if (sink_) sink_->setVolume(float(volume_));
}

void AudioPlayer::start(double atSec)
{
    if (!sink_ || !provider_) return;
    stop();
    startSec_ = nextSec_ = atSec;
    ended_ = false;
    dev_ = sink_->start();
    if (!dev_) return;
    feed();
    timer_.start();
}

void AudioPlayer::stop()
{
    timer_.stop();
    if (sink_) sink_->stop();
    dev_ = nullptr;
}

double AudioPlayer::position() const
{
    if (!sink_ || !dev_) return startSec_;
    return startSec_ + sink_->processedUSecs() / 1e6;
}

void AudioPlayer::feed()
{
    if (!sink_ || !dev_ || ended_) return;
    // so viele Blöcke nachschieben, wie Platz ist
    for (int guard = 0; guard < 8; ++guard) {
        qint64 free = sink_->bytesFree();
        if (free < kRate / 10 * 2 * 4) break; // weniger als 0,1 s frei
        double len = std::min(0.2, double(free) / (kRate * 2 * 4));
        std::vector<float> buf;
        if (!provider_(nextSec_, len, buf) || buf.empty()) {
            ended_ = true;
            break;
        }
        dev_->write(reinterpret_cast<const char*>(buf.data()), qint64(buf.size() * sizeof(float)));
        nextSec_ += double(buf.size() / 2) / kRate;
    }
}

} // namespace va::app
