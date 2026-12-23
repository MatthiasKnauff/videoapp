#include "clippanel.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <functional>

namespace va::app {

static QSlider* slider(int lo, int hi, int val)
{
    auto* s = new QSlider(Qt::Horizontal);
    s->setRange(lo, hi);
    s->setValue(val);
    return s;
}

ClipPanel::ClipPanel(QWidget* parent)
    : QWidget(parent)
{
    build();
    setClip(nullptr, nullptr, 0);
}

/// Zeile mit Regler und mitlaufender Wertanzeige
static void addValueRow(QFormLayout* form, const QString& name, QSlider* s, std::function<QString(int)> text)
{
    auto* l = new QLabel(text(s->value()));
    l->setMinimumWidth(48);
    l->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    l->setProperty("muted", true);
    QObject::connect(s, &QSlider::valueChanged, l, [l, text](int v) { l->setText(text(v)); });
    auto* row = new QWidget;
    auto* h = new QHBoxLayout(row);
    h->setContentsMargins(0, 0, 0, 0);
    h->addWidget(s, 1);
    h->addWidget(l);
    form->addRow(name, row);
}

void ClipPanel::build()
{
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    title_ = new QLabel("Kein Clip gewählt");
    title_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    title_->setTextFormat(Qt::RichText);
    title_->setContentsMargins(12, 10, 12, 8);
    title_->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    title_->setMinimumHeight(2 * title_->fontMetrics().lineSpacing() + 20); // Name und Zeitbereich
    outer->addWidget(title_);
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    body_ = new QWidget;
    scroll->setWidget(body_);
    outer->addWidget(scroll, 1);
    auto* lay = new QVBoxLayout(body_);
    lay->setContentsMargins(12, 0, 8, 12);
    lay->setSpacing(4);

    // Blick
    auto* gView = new QGroupBox("Blick");
    auto* fv = new QFormLayout(gView);
    kind_ = new QComboBox;
    kind_->setToolTip("Projektion des Ausschnitts: Automatisch wählt nach Sichtfeld (bis 100° linear, bis 170° Dewarp, darüber Kleiner Planet)");
    kind_->addItem("Automatisch (nach Sichtfeld)", int(ViewKind::Auto));
    kind_->addItem("Linear (geradlinig)", int(ViewKind::Flat));
    kind_->addItem("Dewarp / UltraWide (Panini)", int(ViewKind::Panini));
    kind_->addItem("MegaView (zylindrisch)", int(ViewKind::Cylindrical));
    kind_->addItem("Fischauge", int(ViewKind::Fisheye));
    kind_->addItem("Kleiner Planet / Kristallkugel", int(ViewKind::Stereographic));
    kind_->addItem("Rundumbild 360°", int(ViewKind::Equirect));
    fv->addRow("Art", kind_);
    templates_ = new QComboBox;
    templates_->setToolTip("Setzt die Keyframes (bzw. Tempo) des Clips auf eine fertige Bewegung – danach frei anpassbar");
    templates_->addItem("Bewegungsvorlage wählen …", "");
    templates_->addItem("Kleiner Planet → Normal", "planet-normal");
    templates_->addItem("Normal → Kleiner Planet", "normal-planet");
    templates_->addItem("Kristallkugel → Normal", "kugel-normal");
    templates_->addItem("Rundblick 360° (Orbit)", "orbit");
    templates_->addItem("Himmel → Vorne", "himmel-vorne");
    templates_->addItem("Hineinzoomen", "zoom-rein");
    templates_->addItem("Herauszoomen", "zoom-raus");
    templates_->addItem("Selfie (Blick auf den Träger)", "selfie");
    templates_->addItem("Vorne (Blick in Laufrichtung)", "vorne");
    templates_->addItem("Hyperlapse (4×, Richtung fest)", "hyperlapse");
    templates_->addItem("Speed Ramp: schnell hin, dann abbremsen (auf Beat)", "speedramp");
    templates_->addItem("Speed Ramp umgekehrt: langsam, dann schnell", "speedramp-up");
    fv->addRow("Vorlage", templates_);
    auto addSlider = [&](const QString& name, QSlider*& s, QLabel*& l, int lo, int hi, int val) {
        s = slider(lo, hi, val);
        l = new QLabel;
        l->setMinimumWidth(48);
        l->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        l->setProperty("muted", true);
        auto* row = new QWidget;
        auto* h = new QHBoxLayout(row);
        h->setContentsMargins(0, 0, 0, 0);
        h->addWidget(s, 1);
        h->addWidget(l);
        fv->addRow(name, row);
    };
    addSlider("Schwenk", yaw_, yawL_, -180, 180, 0);
    addSlider("Neigung", pitch_, pitchL_, -90, 90, 0);
    addSlider("Horizont", roll_, rollL_, -180, 180, 0);
    addSlider("Sichtfeld", fov_, fovL_, 30, 360, 110);
    lay->addWidget(gView);

    // Keyframes
    auto* gKeys = new QGroupBox("Blickführung (Keyframes)");
    auto* kl = new QVBoxLayout(gKeys);
    keys_ = new QListWidget;
    keys_->setMaximumHeight(90);
    kl->addWidget(keys_);
    auto* kb = new QHBoxLayout;
    addKey_ = new QPushButton("Hier setzen");
    delKey_ = new QPushButton("Entfernen");
    kb->addWidget(addKey_);
    kb->addWidget(delKey_);
    kl->addLayout(kb);
    auto* trackBtn = new QPushButton("Motiv verfolgen");
    trackBtn->setToolTip("Danach im Bild auf das Motiv klicken: Der Blick folgt ihm über den ganzen Clip (Keyframes werden erzeugt)");
    kl->addWidget(trackBtn);
    connect(trackBtn, &QPushButton::clicked, this, &ClipPanel::trackRequested);
    auto* ef = new QFormLayout;
    easing_ = new QComboBox;
    easing_->setToolTip("Wie der Blick zum nächsten Keyframe läuft: weich (beschleunigt/bremst), linear (gleichmäßig), halten (springt am Ende)");
    easing_->addItems({ "weich", "linear", "halten" });
    ef->addRow("Bewegung", easing_);
    kl->addLayout(ef);
    lay->addWidget(gKeys);

    // Tempo / Spiegeln / Stabilisierung
    auto* gPlay = new QGroupBox("Wiedergabe");
    auto* fp = new QFormLayout(gPlay);
    speed_ = new QComboBox;
    speed_->setToolTip("Festes Tempo des Clips (Zeitlupe/Zeitraffer); mit Tempo-Rampe darunter gleitend");
    for (double v : { 0.25, 0.5, 0.75, 1.0, 1.5, 2.0, 3.0, 4.0, 8.0 }) speed_->addItem(QString("%1×").arg(v), v);
    speed_->addItem("Rückwärts 1×", -1.0);
    fp->addRow("Tempo", speed_);
    // Tempo-Rampe: Stützstellen in der Quellzeit, dazwischen gleitend
    rampList_ = new QListWidget;
    rampList_->setMaximumHeight(70);
    rampList_->setToolTip("Stützstellen in der Quellzeit; dazwischen ändert sich das Tempo gleitend (Speed Ramp)");
    fp->addRow("Tempo-Rampe", rampList_);
    auto* rrow = new QWidget;
    auto* rh = new QHBoxLayout(rrow);
    rh->setContentsMargins(0, 0, 0, 0);
    rampSpeed_ = new QDoubleSpinBox;
    rampSpeed_->setRange(0.1, 16.0);
    rampSpeed_->setSingleStep(0.25);
    rampSpeed_->setValue(1.0);
    rampSpeed_->setSuffix("×");
    rampAdd_ = new QPushButton("Setzen");
    rampDel_ = new QPushButton("Entfernen");
    rampClear_ = new QPushButton("Rampe löschen");
    rh->addWidget(rampSpeed_, 1);
    rh->addWidget(rampAdd_);
    fp->addRow("", rrow);
    auto* rrow2 = new QWidget;
    auto* rh2 = new QHBoxLayout(rrow2);
    rh2->setContentsMargins(0, 0, 0, 0);
    rh2->addWidget(rampDel_);
    rh2->addWidget(rampClear_);
    fp->addRow("", rrow2);
    mirror_ = new QCheckBox("Spiegeln");
    fp->addRow("", mirror_);
    stab_ = new QComboBox;
    stab_->addItem("Projektstandard", "standard");
    stab_->addItem("Aus", stabModeName(StabMode::Off));
    stab_->addItem("Horizont gerade, Richtung folgt", stabModeName(StabMode::HorizonFollow));
    stab_->addItem("Richtung fest", stabModeName(StabMode::DirectionLock));
    stab_->addItem("Nur Horizont", stabModeName(StabMode::HorizonOnly));
    fp->addRow("Stabilisierung", stab_);
    gain_ = slider(0, 200, 100);
    addValueRow(fp, "Lautstärke", gain_, [](int v) { return QString("%1 %").arg(v); });
    lay->addWidget(gPlay);

    // Übergang
    auto* gTr = new QGroupBox("Übergang zum nächsten Clip");
    auto* ft = new QFormLayout(gTr);
    transition_ = new QComboBox;
    const char* names[] = { "keiner", "ueberblenden", "schwarz", "weiss", "wischen-rechts", "wischen-links", "wischen-hoch", "wischen-runter", "zoom", "kreis", "schwenk" };
    const char* labels[] = { "Keiner (harter Schnitt)", "Überblenden", "Über Schwarz", "Über Weiß", "Wischen nach rechts", "Wischen nach links", "Wischen nach oben", "Wischen nach unten", "Zoom", "Kreis", "Schwenk" };
    for (int i = 0; i < 11; ++i) transition_->addItem(labels[i], names[i]);
    ft->addRow("Art", transition_);
    transDur_ = new QDoubleSpinBox;
    transDur_->setRange(0.1, 5.0);
    transDur_->setSingleStep(0.1);
    transDur_->setSuffix(" s");
    ft->addRow("Dauer", transDur_);
    lay->addWidget(gTr);

    // Farbe
    auto* gCol = new QGroupBox("Farbe");
    auto* fc = new QFormLayout(gCol);
    expo_ = slider(-300, 300, 0);
    bright_ = slider(-100, 100, 0);
    contrast_ = slider(50, 200, 100);
    sat_ = slider(0, 200, 100);
    addValueRow(fc, "Belichtung", expo_, [](int v) { return QString("%1 EV").arg(v / 100.0, 0, 'f', 1); });
    addValueRow(fc, "Helligkeit", bright_, [](int v) { return QString::number(v); });
    addValueRow(fc, "Kontrast", contrast_, [](int v) { return QString::number(v); });
    addValueRow(fc, "Sättigung", sat_, [](int v) { return QString::number(v); });
    sharp_ = slider(0, 100, 0);
    addValueRow(fc, "Schärfe", sharp_, [](int v) { return QString::number(v); });
    denoise_ = slider(0, 100, 0);
    denoise_->setToolTip("Entrauschen (räumlich und über Nachbarbilder) – für Nachtaufnahmen");
    addValueRow(fc, "Entrauschen", denoise_, [](int v) { return QString::number(v); });
    lay->addWidget(gCol);

    del_ = new QPushButton("Clip löschen");
    lay->addWidget(del_);
    lay->addStretch(1);

    for (QGroupBox* g : body_->findChildren<QGroupBox*>()) g->layout()->setContentsMargins(0, 0, 0, 0);
    // Auswahlfelder dürfen schmaler als ihr längster Eintrag werden (sonst wird die Leiste abgeschnitten)
    for (QComboBox* c : body_->findChildren<QComboBox*>()) {
        c->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        c->setMinimumContentsLength(8);
        c->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

    // Verbindungen
    auto viewSlider = [&](QSlider* s) {
        connect(s, &QSlider::valueChanged, this, [this] { applyView(false); });
        connect(s, &QSlider::sliderReleased, this, [this] { applyView(true); });
    };
    viewSlider(yaw_);
    viewSlider(pitch_);
    viewSlider(roll_);
    viewSlider(fov_);
    connect(kind_, &QComboBox::currentIndexChanged, this, [this] { applyView(true); });
    connect(templates_, &QComboBox::currentIndexChanged, this, [this](int idx) {
        if (syncing_ || !clip_ || idx <= 0) return;
        applyTemplate(templates_->currentData().toString());
        QSignalBlocker b(templates_);
        templates_->setCurrentIndex(0);
    });
    connect(easing_, &QComboBox::currentIndexChanged, this, [this] {
        if (syncing_ || !clip_) return;
        if (Keyframe* k = currentKeyframe()) k->easing = easing_->currentText();
        emit changed(true);
    });
    connect(addKey_, &QPushButton::clicked, this, [this] {
        if (!clip_ || !ensureKeyframeAt(clipTime_)) return;
        refreshKeyframes();
        emit changed(true);
    });
    connect(delKey_, &QPushButton::clicked, this, [this] {
        if (!clip_ || clip_->keyframes.size() <= 1) return;
        int row = keys_->currentRow();
        if (row < 0 || row >= int(clip_->keyframes.size())) return;
        clip_->keyframes.erase(clip_->keyframes.begin() + row);
        refreshKeyframes();
        emit changed(true);
    });
    connect(keys_, &QListWidget::currentRowChanged, this, [this](int row) {
        if (syncing_ || !clip_ || row < 0 || row >= int(clip_->keyframes.size())) return;
        emit keyframeSelected(clip_->keyframes[size_t(row)].t);
    });
    connect(speed_, &QComboBox::currentIndexChanged, this, [this] {
        if (syncing_ || !clip_) return;
        clip_->speed = speed_->currentData().toDouble();
        emit changed(true);
    });
    connect(rampAdd_, &QPushButton::clicked, this, [this] {
        if (!clip_) return;
        double srcRel = clip_->srcAtOut(clipTime_);
        auto& r = clip_->speedRamp;
        auto it = std::find_if(r.begin(), r.end(), [&](const auto& e) { return std::abs(e.first - srcRel) < 0.05; });
        if (it != r.end()) it->second = rampSpeed_->value();
        else r.emplace_back(srcRel, rampSpeed_->value());
        std::sort(r.begin(), r.end());
        for (Keyframe& k : clip_->keyframes) k.t = std::min(k.t, clip_->outLength());
        refreshRamp();
        emit changed(true);
    });
    connect(rampDel_, &QPushButton::clicked, this, [this] {
        if (!clip_) return;
        int row = rampList_->currentRow();
        if (row < 0 || row >= int(clip_->speedRamp.size())) return;
        clip_->speedRamp.erase(clip_->speedRamp.begin() + row);
        refreshRamp();
        emit changed(true);
    });
    connect(rampClear_, &QPushButton::clicked, this, [this] {
        if (!clip_ || clip_->speedRamp.empty()) return;
        clip_->speedRamp.clear();
        refreshRamp();
        emit changed(true);
    });
    connect(mirror_, &QCheckBox::toggled, this, [this](bool on) {
        if (syncing_ || !clip_) return;
        clip_->mirror = on;
        emit changed(true);
    });
    connect(stab_, &QComboBox::currentIndexChanged, this, [this] {
        if (syncing_ || !clip_) return;
        QString v = stab_->currentData().toString();
        clip_->stabDefault = v == "standard";
        if (!clip_->stabDefault) clip_->stab = stabModeFromName(v);
        emit changed(true);
    });
    connect(transition_, &QComboBox::currentIndexChanged, this, [this] {
        if (syncing_ || !clip_) return;
        clip_->transition.type = transition_->currentData().toString();
        emit changed(true);
    });
    connect(transDur_, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        if (syncing_ || !clip_) return;
        clip_->transition.duration = v;
        emit changed(true);
    });
    auto colorSlider = [&](QSlider* s) {
        connect(s, &QSlider::valueChanged, this, [this] {
            if (syncing_ || !clip_) return;
            clip_->color.exposure = expo_->value() / 100.0;
            clip_->color.brightness = bright_->value() / 200.0;
            clip_->color.contrast = contrast_->value() / 100.0;
            clip_->color.saturation = sat_->value() / 100.0;
            clip_->color.sharpness = sharp_->value() / 100.0;
            clip_->color.denoise = denoise_->value() / 100.0;
            clip_->gain = gain_->value() / 100.0;
            emit changed(false);
        });
        connect(s, &QSlider::sliderReleased, this, [this] { emit changed(true); });
    };
    colorSlider(expo_);
    colorSlider(bright_);
    colorSlider(contrast_);
    colorSlider(sat_);
    colorSlider(sharp_);
    colorSlider(denoise_);
    colorSlider(gain_);
    connect(del_, &QPushButton::clicked, this, &ClipPanel::deleteRequested);
}

void ClipPanel::setEnabledAll(bool on)
{
    body_->setEnabled(on);
}

void ClipPanel::setClip(Project* p, Clip* c, double clipTime)
{
    project_ = p;
    clip_ = c;
    clipTime_ = clipTime;
    setEnabledAll(c != nullptr);
    if (!c) {
        title_->setText("<b>Kein Clip gewählt</b>");
        keys_->clear();
        return;
    }
    const MediaItem* m = p ? p->mediaById(c->mediaId) : nullptr;
    title_->setText(QString("<b>%1</b><br><span style=\"color:#959ea8\">%2 – %3 s</span>").arg(m ? m->name.toHtmlEscaped() : "?").arg(c->start, 0, 'f', 1).arg(c->end, 0, 'f', 1));
    syncFromClip();
}

void ClipPanel::setClipTime(double t)
{
    clipTime_ = t;
    if (!clip_) return;
    // Regler zeigen den interpolierten Blick zur aktuellen Zeit
    syncing_ = true;
    ViewState v = clip_->viewAtClipTime(t);
    yaw_->setValue(int(std::lround(v.yaw)));
    pitch_->setValue(int(std::lround(v.pitch)));
    roll_->setValue(int(std::lround(v.roll)));
    fov_->setValue(int(std::lround(v.fov)));
    yawL_->setText(QString("%1°").arg(v.yaw, 0, 'f', 0));
    pitchL_->setText(QString("%1°").arg(v.pitch, 0, 'f', 0));
    rollL_->setText(QString("%1°").arg(v.roll, 0, 'f', 0));
    fovL_->setText(QString("%1°").arg(v.fov, 0, 'f', 0));
    kind_->setCurrentIndex(std::max(0, kind_->findData(int(v.kind))));
    // nächstliegender Keyframe in der Liste
    int best = -1;
    double bd = 1e9;
    for (size_t i = 0; i < clip_->keyframes.size(); ++i) {
        double d = std::abs(clip_->keyframes[i].t - t);
        if (d < bd) { bd = d; best = int(i); }
    }
    if (best >= 0) {
        keys_->setCurrentRow(best);
        easing_->setCurrentText(clip_->keyframes[size_t(best)].easing);
    }
    syncing_ = false;
}

void ClipPanel::syncFromClip()
{
    if (!clip_) return;
    syncing_ = true;
    refreshKeyframes();
    int si = speed_->findData(clip_->speed);
    if (si < 0) {
        speed_->addItem(QString("%1×").arg(clip_->speed), clip_->speed);
        si = speed_->count() - 1;
    }
    speed_->setCurrentIndex(si);
    refreshRamp();
    mirror_->setChecked(clip_->mirror);
    stab_->setCurrentIndex(clip_->stabDefault ? 0 : std::max(0, stab_->findData(stabModeName(clip_->stab))));
    transition_->setCurrentIndex(std::max(0, transition_->findData(clip_->transition.type)));
    transDur_->setValue(clip_->transition.duration);
    expo_->setValue(int(std::lround(clip_->color.exposure * 100)));
    bright_->setValue(int(std::lround(clip_->color.brightness * 200)));
    contrast_->setValue(int(std::lround(clip_->color.contrast * 100)));
    sat_->setValue(int(std::lround(clip_->color.saturation * 100)));
    sharp_->setValue(int(std::lround(clip_->color.sharpness * 100)));
    denoise_->setValue(int(std::lround(clip_->color.denoise * 100)));
    gain_->setValue(int(std::lround(clip_->gain * 100)));
    syncing_ = false;
    setClipTime(clipTime_);
}

void ClipPanel::refreshRamp()
{
    rampList_->clear();
    if (!clip_) return;
    for (const auto& [t, sp] : clip_->speedRamp) rampList_->addItem(QString("bei %1 s: %2×").arg(t, 0, 'f', 1).arg(sp, 0, 'f', 2));
    speed_->setEnabled(clip_->speedRamp.empty());
}

void ClipPanel::refreshKeyframes()
{
    syncing_ = true;
    keys_->clear();
    if (clip_)
        for (const Keyframe& k : clip_->keyframes)
            keys_->addItem(QString("%1 s  ·  %2° / %3°  ·  %4°  ·  %5").arg(k.t, 0, 'f', 1).arg(k.yaw, 0, 'f', 0).arg(k.pitch, 0, 'f', 0).arg(k.fov, 0, 'f', 0).arg(viewKindName(k.kind)));
    syncing_ = false;
}

void ClipPanel::applyTemplate(const QString& name)
{
    if (!clip_) return;
    double len = clip_->outLength();
    ViewState cur = clip_->viewAtClipTime(0);
    auto key = [&](double t, double yaw, double pitch, double fov, ViewKind kind, const QString& easing = "weich") {
        Keyframe k;
        k.t = t;
        k.yaw = yaw;
        k.pitch = pitch;
        k.roll = 0;
        k.fov = fov;
        k.kind = kind;
        k.easing = easing;
        return k;
    };
    std::vector<Keyframe> ks;
    if (name == "planet-normal") {
        ks = { key(0, cur.yaw, -90, 300, ViewKind::Stereographic), key(len, cur.yaw, 0, 110, ViewKind::Auto) };
    } else if (name == "normal-planet") {
        ks = { key(0, cur.yaw, 0, 110, ViewKind::Auto), key(len, cur.yaw, -90, 300, ViewKind::Stereographic) };
    } else if (name == "kugel-normal") {
        ks = { key(0, cur.yaw, 0, 330, ViewKind::Stereographic), key(len, cur.yaw, 0, 110, ViewKind::Auto) };
    } else if (name == "orbit") {
        for (int i = 0; i <= 4; ++i) ks.push_back(key(len * i / 4, cur.yaw + 90.0 * i, cur.pitch, cur.fov, cur.kind, "linear"));
    } else if (name == "himmel-vorne") {
        ks = { key(0, cur.yaw, 85, 120, ViewKind::Auto), key(len, cur.yaw, 0, 110, ViewKind::Auto) };
    } else if (name == "zoom-rein") {
        ks = { key(0, cur.yaw, cur.pitch, 150, ViewKind::Auto), key(len, cur.yaw, cur.pitch, 70, ViewKind::Auto) };
    } else if (name == "zoom-raus") {
        ks = { key(0, cur.yaw, cur.pitch, 70, ViewKind::Auto), key(len, cur.yaw, cur.pitch, 150, ViewKind::Auto) };
    } else if (name == "selfie") {
        ks = { key(0, 180, -10, 110, ViewKind::Auto) };
    } else if (name == "vorne") {
        ks = { key(0, 0, 0, 110, ViewKind::Auto) };
    } else if (name == "speedramp" || name == "speedramp-up") {
        // Velocity Edit: 4× bis zum Bremspunkt, dann 1× (bzw. umgekehrt). Bremspunkt: 60 % der Quelldauer,
        // mit Musik so verschoben, dass er im Film auf einen Beat fällt.
        double len = clip_->length();
        bool up = name == "speedramp-up";
        double fast = 4.0, slow = 1.0;
        double brake = len * (up ? 0.4 : 0.6);
        clip_->speedRamp = up ? std::vector<std::pair<double, double>> { { 0.0, slow }, { brake - 0.15 * len, slow }, { brake + 0.1 * len, fast }, { len, fast } }
                              : std::vector<std::pair<double, double>> { { 0.0, fast }, { brake - 0.1 * len, fast }, { brake + 0.15 * len, slow }, { len, slow } };
        if (project_ && project_->music && project_->music->bpm > 0 && !up) {
            // Bremsmoment im Film auf den nächsten Beat legen (Clipanfang gilt als Beat-Raster-Nullpunkt)
            double beat = 60.0 / project_->music->bpm;
            double outBrake = clip_->outAtSrc(brake);
            double target = std::round(outBrake / beat) * beat;
            // Quellzeit des Bremspunkts verschieben, bis die Ausgabezeit passt (Rampe skalieren)
            for (int it = 0; it < 12; ++it) {
                double cur = clip_->outAtSrc(brake);
                double diff = target - cur;
                if (std::abs(diff) < 0.01) break;
                brake = std::clamp(brake + diff * fast * 0.5, 0.2 * len, 0.9 * len);
                clip_->speedRamp = { { 0.0, fast }, { brake - 0.1 * len, fast }, { brake + 0.15 * len, slow }, { len, slow } };
            }
        }
        for (Keyframe& k : clip_->keyframes) k.t = std::min(k.t, clip_->outLength());
        syncFromClip();
        emit changed(true);
        return;
    } else if (name == "hyperlapse") {
        clip_->speed = 4.0;
        clip_->stabDefault = false;
        clip_->stab = StabMode::DirectionLock;
        syncFromClip();
        emit changed(true);
        return;
    }
    if (ks.empty()) return;
    clip_->keyframes = ks;
    refreshKeyframes();
    setClipTime(clipTime_);
    emit changed(true);
}

Keyframe* ClipPanel::currentKeyframe()
{
    if (!clip_ || clip_->keyframes.empty()) return nullptr;
    // Keyframe an der aktuellen Zeit (±0,05 s) oder – bei nur einem – dieser
    for (Keyframe& k : clip_->keyframes)
        if (std::abs(k.t - clipTime_) < 0.05) return &k;
    if (clip_->keyframes.size() == 1) return &clip_->keyframes[0];
    return nullptr;
}

Keyframe* ClipPanel::ensureKeyframeAt(double t)
{
    // Keyframe an Zeit t (±0,05 s) liefern, sonst mit dem dort interpolierten Blick neu anlegen
    if (!clip_) return nullptr;
    for (Keyframe& k : clip_->keyframes)
        if (std::abs(k.t - t) < 0.05) return &k;
    ViewState v = clip_->viewAtClipTime(t);
    Keyframe nk;
    nk.t = t;
    nk.yaw = v.yaw;
    nk.pitch = v.pitch;
    nk.roll = v.roll;
    nk.fov = v.fov;
    nk.kind = v.kind;
    clip_->keyframes.push_back(nk);
    std::sort(clip_->keyframes.begin(), clip_->keyframes.end(), [](const Keyframe& a, const Keyframe& b) { return a.t < b.t; });
    for (Keyframe& k : clip_->keyframes)
        if (std::abs(k.t - t) < 0.05) return &k;
    return nullptr;
}

void ClipPanel::applyView(bool finished)
{
    if (syncing_ || !clip_) return;
    Keyframe* k = currentKeyframe();
    if (!k) {
        k = ensureKeyframeAt(clipTime_); // zwischen Keyframes: neuen anlegen
        refreshKeyframes();
    }
    if (!k) return;
    k->yaw = yaw_->value();
    k->pitch = pitch_->value();
    k->roll = roll_->value();
    k->fov = fov_->value();
    k->kind = ViewKind(kind_->currentData().toInt());
    yawL_->setText(QString("%1°").arg(k->yaw, 0, 'f', 0));
    pitchL_->setText(QString("%1°").arg(k->pitch, 0, 'f', 0));
    rollL_->setText(QString("%1°").arg(k->roll, 0, 'f', 0));
    fovL_->setText(QString("%1°").arg(k->fov, 0, 'f', 0));
    if (finished) refreshKeyframes();
    emit changed(finished);
}

} // namespace va::app
