// Tonwiedergabe für die Vorschau: liefert Blöcke aus einer Quelle (Datei-Ton oder gemischter Film-Ton)
// an die Soundkarte; die Wiedergabeuhr des Tons führt das Bild.
#pragma once
#include <QAudioSink>
#include <QIODevice>
#include <QObject>
#include <QTimer>
#include <functional>
#include <memory>
#include <vector>

namespace va::app {

class AudioPlayer : public QObject {
    Q_OBJECT
public:
    /// Quelle: füllt out mit interleaved Stereo-Float (48 kHz) ab Sekunde start, Länge len; false = Ende.
    using Provider = std::function<bool(double start, double len, std::vector<float>& out)>;
    explicit AudioPlayer(QObject* parent = nullptr);
    ~AudioPlayer() override;
    void setProvider(Provider p) { provider_ = std::move(p); }
    void start(double atSec);
    void stop();
    bool playing() const { return sink_ && sink_->state() == QAudio::ActiveState; }
    /// Wiedergabeposition in Sekunden (nach der Uhr der Soundkarte)
    double position() const;
    void setVolume(double v);
    bool available() const { return available_; }

private:
    void feed();
    Provider provider_;
    std::unique_ptr<QAudioSink> sink_;
    QIODevice* dev_ = nullptr;
    QTimer timer_;
    double startSec_ = 0, nextSec_ = 0;
    bool ended_ = false, available_ = false;
    double volume_ = 1.0;
    static constexpr int kRate = 48000;
};

} // namespace va::app
