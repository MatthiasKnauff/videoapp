#include "mainwindow.h"
#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QButtonGroup>
#include <QCloseEvent>
#include <QComboBox>
#include <QDateTime>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QFormLayout>
#include <QDialog>
#include <QMimeData>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QSlider>
#include <QSplitter>
#include <QStatusBar>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <QFrame>
#include <QGridLayout>
#include <QGroupBox>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>
#include <QStyledItemDelegate>
#include <cmath>
#include <map>
#include <QCheckBox>
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrent>
#include "audioplayer.h"
#include "core/beats.h"
#include "core/track.h"
#include "clippanel.h"
#include "engine/exporter.h"
#include "engine/source.h"
#include "exportdialog.h"
#include "musicdialog.h"
#include "settingsdialog.h"
#include "theme.h"
#include "timeline.h"
#include "viewer.h"

namespace va::app {

static QString fmtTime(double s)
{
    if (s < 0) s = 0;
    int m = int(s / 60);
    double r = s - m * 60;
    return QString("%1:%2").arg(m, 2, 10, QChar('0')).arg(r, 4, 'f', 1, QChar('0'));
}

static const int kInfoRole = Qt::UserRole + 1, kProgressRole = Qt::UserRole + 2;

/// Zeile der Dateiliste: Vorschaubild, Name (in der Mitte gekürzt), Angaben und Import-Fortschritt
class MediaDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const override { return QSize(100, 58); }
    void paint(QPainter* g, const QStyleOptionViewItem& o, const QModelIndex& i) const override
    {
        g->save();
        g->setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        QRectF r = QRectF(o.rect).adjusted(0, 1, 0, -1);
        QPainterPath back;
        back.addRoundedRect(r, 7, 7);
        if (o.state & QStyle::State_Selected) g->fillPath(back, QColor(0x2f, 0x36, 0x3d));
        else if (o.state & QStyle::State_MouseOver) g->fillPath(back, theme::kField);
        QRectF th(r.left() + 6, r.top() + 6, 58, r.height() - 12);
        QPainterPath clip;
        clip.addRoundedRect(th, 4, 4);
        g->fillPath(clip, theme::kBack);
        QPixmap pm = i.data(Qt::DecorationRole).value<QIcon>().pixmap(QSize(192, 192));
        if (!pm.isNull()) {
            g->save();
            g->setClipPath(clip);
            QSizeF s = QSizeF(pm.size()).scaled(th.size(), Qt::KeepAspectRatioByExpanding);
            g->drawPixmap(QRectF(th.center() - QPointF(s.width() / 2, s.height() / 2), s), pm, QRectF(pm.rect()));
            g->restore();
        }
        QRectF t(th.right() + 9, r.top() + 8, r.right() - th.right() - 15, 18);
        g->setPen(theme::kText);
        g->drawText(t, Qt::AlignVCenter, o.fontMetrics.elidedText(i.data().toString(), Qt::ElideMiddle, int(t.width())));
        t.translate(0, 20);
        double p = i.data(kProgressRole).toDouble();
        g->setPen(theme::kMuted);
        QString info = p >= 0 ? QString("Vorschau … %1 %").arg(int(p * 100)) : i.data(kInfoRole).toString();
        g->drawText(t, Qt::AlignVCenter, o.fontMetrics.elidedText(info, Qt::ElideRight, int(t.width())));
        if (p >= 0) {
            g->fillRect(QRectF(t.left(), r.bottom() - 5, t.width(), 2), theme::kLine);
            g->fillRect(QRectF(t.left(), r.bottom() - 5, t.width() * p, 2), theme::kAccent);
        }
        g->restore();
    }
};

MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent)
{
    setWindowTitle("Video-App");
    setAcceptDrops(true);
    cacheDir_ = engine::defaultCacheDir();
    importer_ = new Importer(this);
    importer_->setCacheDir(cacheDir_);
    audio_ = new AudioPlayer(this);
    buildUi();
    buildToolbar();
    applyProjectToUi();
    QSettings st;
    if (!restoreGeometry(st.value("win/geometry").toByteArray())) resize(QSize(1500, 950).boundedTo(screen()->availableSize()));
    restoreState(st.value("win/state").toByteArray(), 2);
    timer_.setTimerType(Qt::PreciseTimer);
    connect(&timer_, &QTimer::timeout, this, &MainWindow::tick);
    autosaveTimer_.setInterval(120000);
    connect(&autosaveTimer_, &QTimer::timeout, this, &MainWindow::autosave);
    autosaveTimer_.start();
    lastSnapshot_ = QJsonDocument(project_.toJson()).toJson(QJsonDocument::Compact);

    connect(importer_, &Importer::inspected, this, [this](const MediaItem& m) {
        // Datei schon im Projekt? (gleicher Pfad) → ersetzen
        for (auto& e : project_.media)
            if (e.path == m.path) {
                QString id = e.id;
                e = m;
                e.id = id;
                refreshMediaList();
                return;
            }
        project_.media.push_back(m);
        importProgress_[m.id] = 0;
        refreshMediaList();
        if (mediaId_.isEmpty()) selectMedia(m.id);
        projectChanged(true);
    });
    connect(importer_, &Importer::progress, this, [this](const QString& id, double f, const QString& t) {
        importProgress_[id] = f;
        status_->setText(QString("Vorschau wird erzeugt … %1 % %2").arg(int(f * 100)).arg(t));
        refreshMediaList();
    });
    connect(importer_, &Importer::proxyReady, this, [this](const QString& id, const QString& path) {
        importProgress_.remove(id);
        if (MediaItem* m = project_.mediaById(id)) m->proxyPath = path;
        refreshMediaList();
        viewer_->setProject(&project_, cacheDir_);
        render();
        startStitchedThumbnails(id);
    });
    thumbTimer_.setInterval(15);
    connect(&thumbTimer_, &QTimer::timeout, this, &MainWindow::stitchNextThumbnail);
    connect(importer_, &Importer::thumbnailsReady, this, [this](const Thumbnails& th) {
        timeline_->setThumbnails(th);
        if (!th.images.isEmpty())
            for (int i = 0; i < mediaList_->count(); ++i)
                if (mediaList_->item(i)->data(Qt::UserRole).toString() == th.mediaId) mediaList_->item(i)->setIcon(QIcon(QPixmap::fromImage(th.images[th.images.size() / 2])));
    });
    connect(importer_, &Importer::failed, this, [this](const QString& path, const QString& err) {
        status_->setText("Import fehlgeschlagen: " + QFileInfo(path).fileName() + " – " + err);
    });
    connect(importer_, &Importer::queueEmpty, this, [this] { status_->setText("Bereit."); });
}

MainWindow::~MainWindow() = default;

void MainWindow::buildUi()
{
    auto* central = new QWidget;
    auto* v = new QVBoxLayout(central);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);
    auto* split = new QSplitter(Qt::Vertical);

    // Vorschau + Transport
    auto* top = new QWidget;
    auto* tl = new QVBoxLayout(top);
    tl->setContentsMargins(0, 0, 0, 0);
    viewer_ = new Viewer;
    tl->addWidget(viewer_, 1);
    // Transport: links Zeit und Clip-Menü, Mitte Abspielen, rechts Ton und Zoom
    auto* tr = new QGridLayout;
    tr->setContentsMargins(12, 8, 12, 6);
    auto* left = new QHBoxLayout;
    timeLabel_ = new QLabel("00:00.0 / 00:00.0");
    timeLabel_->setMinimumWidth(130);
    timeLabel_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
    left->addWidget(timeLabel_);
    clipBtn_ = new QToolButton;
    clipBtn_->setPopupMode(QToolButton::InstantPopup);
    left->addWidget(clipBtn_);
    left->addStretch(1);
    playBtn_ = new QToolButton;
    playBtn_->setObjectName("play");
    playBtn_->setFixedSize(38, 38);
    playBtn_->setIconSize(QSize(18, 18));
    playBtn_->setToolTip("Abspielen / Pause (Leertaste)");
    playBtn_->setShortcut(Qt::Key_Space);
    showPlaying(false);
    auto* right = new QHBoxLayout;
    right->addStretch(1);
    sound_ = new QCheckBox("Ton");
    sound_->setChecked(QSettings().value("default/sound", true).toBool());
    right->addWidget(sound_);
    right->addSpacing(14);
    auto* zoomLabel = new QLabel("Zoom");
    zoomLabel->setProperty("muted", true);
    right->addWidget(zoomLabel);
    zoom_ = new QSlider(Qt::Horizontal);
    zoom_->setToolTip("Zeitleiste vergrößern (Strg+Mausrad)");
    zoom_->setRange(10, 600);
    zoom_->setValue(10);
    zoom_->setFixedWidth(120);
    right->addWidget(zoom_);
    tr->addLayout(left, 0, 0);
    tr->addWidget(playBtn_, 0, 1);
    tr->addLayout(right, 0, 2);
    tr->setColumnStretch(0, 1);
    tr->setColumnStretch(2, 1);
    tl->addLayout(tr);
    split->addWidget(top);

    timeline_ = new Timeline;
    split->addWidget(timeline_);
    split->setStretchFactor(0, 1);
    split->setStretchFactor(1, 0);
    v->addWidget(split, 1);
    setCentralWidget(central);

    // Medien links
    auto* mediaDock = new QDockWidget("Dateien", this);
    mediaDock->setObjectName("dockMedia");
    mediaDock->setFeatures(QDockWidget::NoDockWidgetFeatures);
    mediaDock->setTitleBarWidget(new QWidget);
    auto* mw = new QWidget;
    mw->setMinimumWidth(272);
    auto* ml = new QVBoxLayout(mw);
    ml->setContentsMargins(12, 10, 12, 12);
    ml->setSpacing(8);
    auto* mh = new QHBoxLayout;
    auto* mediaTitle = new QLabel("Dateien");
    mediaTitle->setProperty("heading", true);
    mh->addWidget(mediaTitle, 1);
    auto* importBtn = new QPushButton("Importieren");
    importBtn->setToolTip("Videos importieren (.insv, .osv, .mp4, .mov) – oder ins Fenster ziehen");
    mh->addWidget(importBtn);
    ml->addLayout(mh);
    mediaList_ = new QListWidget;
    mediaList_->setObjectName("media");
    mediaList_->setItemDelegate(new MediaDelegate(mediaList_));
    mediaList_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    mediaList_->setSpacing(1);
    mediaList_->setContextMenuPolicy(Qt::ActionsContextMenu);
    auto* actRemove = new QAction("Aus dem Projekt entfernen", mediaList_);
    mediaList_->addAction(actRemove);
    ml->addWidget(mediaList_, 1);
    ml->addWidget(buildFilmSettings());
    mediaDock->setWidget(mw);
    addDockWidget(Qt::LeftDockWidgetArea, mediaDock);

    // Clip rechts
    auto* clipDock = new QDockWidget("Clip", this);
    clipDock->setObjectName("dockClip");
    clipDock->setFeatures(QDockWidget::NoDockWidgetFeatures);
    clipDock->setTitleBarWidget(new QWidget);
    clipPanel_ = new ClipPanel;
    clipPanel_->setMinimumWidth(320);
    clipDock->setWidget(clipPanel_);
    addDockWidget(Qt::RightDockWidgetArea, clipDock);
    resizeDocks({ mediaDock, clipDock }, { 272, 330 }, Qt::Horizontal);

    status_ = new QLabel("Bereit.");
    statusBar()->addWidget(status_, 1);
    statusBar()->addPermanentWidget(new QLabel("Im Bild ziehen: Blickrichtung   ·   Mausrad: Sichtfeld   ·   Klick in die Zeitleiste: Clip setzen "));

    // Verbindungen
    connect(importBtn, &QPushButton::clicked, this, [this] {
        QSettings st;
        QStringList files = QFileDialog::getOpenFileNames(this, "Videos importieren", st.value("import/dir").toString(), "Videos (*.insv *.osv *.mp4 *.mov *.MP4 *.MOV *.INSV *.OSV);;Alle Dateien (*)");
        if (files.isEmpty()) return;
        st.setValue("import/dir", QFileInfo(files[0]).absolutePath());
        importFiles(files);
    });
    connect(mediaList_, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* cur, QListWidgetItem*) {
        if (cur) selectMedia(cur->data(Qt::UserRole).toString());
    });
    connect(actRemove, &QAction::triggered, this, [this] {
        if (auto* it = mediaList_->currentItem()) removeMedia(it->data(Qt::UserRole).toString());
    });
    connect(playBtn_, &QToolButton::clicked, this, [this] { play(!playing_); });
    connect(sound_, &QCheckBox::toggled, this, [this](bool on) {
        QSettings().setValue("default/sound", on);
        if (playing_ && !on) audio_->stop();
        if (playing_ && on) {
            play(false);
            play(true);
        }
    });
    connect(zoom_, &QSlider::valueChanged, this, [this](int v) { timeline_->setZoom(v / 10.0); });
    connect(timeline_, &Timeline::zoomChanged, this, [this](double z) {
        QSignalBlocker b(zoom_);
        zoom_->setValue(int(z * 10));
    });
    connect(timeline_, &Timeline::seekRequested, this, [this](double t) {
        play(false);
        seek(t);
    });
    connect(timeline_, &Timeline::clickCut, this, &MainWindow::clickCut);
    connect(timeline_, &Timeline::clipSelected, this, [this](const QString& id) { selectClip(id, false); });
    connect(timeline_, &Timeline::clipEdgesChanged, this, [this](const QString& id, double s, double e, bool done) {
        Clip* c = project_.clipById(id);
        if (!c) return;
        c->start = s;
        c->end = e;
        for (Keyframe& k : c->keyframes) k.t = std::clamp(k.t, 0.0, c->outLength());
        projectChanged(done);
    });
    connect(viewer_, &Viewer::dragged, this, [this](double dy, double dp) {
        double ct = 0;
        if (Keyframe* k = editableKeyframe(ct)) {
            k->yaw = std::fmod(k->yaw + dy + 540.0, 360.0) - 180.0;
            k->pitch = std::clamp(k->pitch + dp, -90.0, 90.0);
            clipPanel_->setClipTime(ct);
            projectChanged(false);
        } else {
            ViewState& fv = freeView(mediaId_);
            fv.yaw = std::fmod(fv.yaw + dy + 540.0, 360.0) - 180.0;
            fv.pitch = std::clamp(fv.pitch + dp, -90.0, 90.0);
            render();
        }
    });
    connect(viewer_, &Viewer::wheelFov, this, [this](double factor) {
        double ct = 0;
        if (Keyframe* k = editableKeyframe(ct)) {
            k->fov = std::clamp(k->fov * factor, 30.0, k->kind == ViewKind::Flat ? 150.0 : 360.0);
            if (k->kind == ViewKind::Flat && k->fov > 100) k->kind = ViewKind::Auto; // über 100°: Projektion automatisch
            clipPanel_->setClipTime(ct);
            projectChanged(true);
        } else {
            ViewState& fv = freeView(mediaId_);
            fv.fov = std::clamp(fv.fov * factor, 30.0, fv.kind == ViewKind::Flat ? 150.0 : 360.0);
            render();
        }
    });
    connect(clipPanel_, &ClipPanel::changed, this, &MainWindow::projectChanged);
    connect(clipPanel_, &ClipPanel::deleteRequested, this, [this] { removeClip(clipId_); });
    connect(clipPanel_, &ClipPanel::trackRequested, this, [this] {
        if (!currentClip()) return;
        play(false);
        trackMode_ = true;
        viewer_->setCursor(Qt::CrossCursor);
        status_->setText("Motivverfolgung: jetzt im Bild auf das Motiv klicken (Esc bricht ab).");
    });
    connect(viewer_, &Viewer::clickedAt, this, [this](const QPoint& pos) {
        if (trackMode_) trackSubject(pos);
    });
    connect(clipPanel_, &ClipPanel::keyframeSelected, this, [this](double t) {
        Clip* c = currentClip();
        if (!c) return;
        play(false);
        int ci = indexOfClip(clipId_);
        if (ci < 0) return;
        if (mode_ == Mode::Film) seek(project_.clipFilmStart(size_t(ci)) + t);
        else seek(c->start + c->srcAtOut(t));
    });
}

void MainWindow::showPlaying(bool on)
{
    playBtn_->setIcon(theme::icon(on ? theme::Glyph::Pause : theme::Glyph::Play, theme::kBack));
}

void MainWindow::buildToolbar()
{
    auto* tb = addToolBar("Haupt");
    tb->setObjectName("tbMain");
    tb->setMovable(false);
    tb->setContextMenuPolicy(Qt::PreventContextMenu);

    auto* projectBtn = new QToolButton;
    projectBtn->setText("Projekt");
    projectBtn->setPopupMode(QToolButton::InstantPopup);
    auto* menu = new QMenu(projectBtn);
    auto* actNew = menu->addAction("Neu", this, &MainWindow::newProject);
    actNew->setShortcut(QKeySequence::New);
    auto* actOpen = menu->addAction("Öffnen …", this, [this] {
        if (!maybeSave()) return;
        QSettings st;
        QString f = QFileDialog::getOpenFileName(this, "Projekt öffnen", st.value("project/dir").toString(), "Video-App-Projekt (*.vaprojekt)");
        if (!f.isEmpty()) openProject(f);
    });
    actOpen->setShortcut(QKeySequence::Open);
    recentMenu_ = menu->addMenu("Zuletzt geöffnet");
    rebuildRecentMenu();
    actSave_ = menu->addAction("Speichern", this, [this] { saveProject(false); });
    actSave_->setShortcut(QKeySequence::Save);
    menu->addSeparator();
    menu->addAction("Einstellungen …", this, [this] {
        SettingsDialog dlg(cacheDir_, this);
        dlg.exec();
    });
    menu->addAction("Tastenkürzel …", this, &MainWindow::showKeys);
    addActions({ actNew, actOpen, actSave_ }); // Tastenkürzel gelten auch bei geschlossenem Menü
    projectBtn->setMenu(menu);
    tb->addWidget(projectBtn);
    actUndo_ = tb->addAction(theme::icon(theme::Glyph::Undo), "Rückgängig", this, &MainWindow::undo);
    actUndo_->setShortcut(QKeySequence::Undo);
    actUndo_->setToolTip("Rückgängig (Strg+Z)");
    actRedo_ = tb->addAction(theme::icon(theme::Glyph::Redo), "Wiederholen", this, &MainWindow::redo);
    actRedo_->setShortcut(QKeySequence::Redo);
    actRedo_->setToolTip("Wiederholen (Strg+Y)");
    tb->setIconSize(QSize(18, 18));
    tb->addSeparator();

    auto segment = [tb] {
        auto* f = new QFrame;
        f->setObjectName("segment");
        auto* l = new QHBoxLayout(f);
        l->setContentsMargins(3, 3, 3, 3);
        l->setSpacing(2);
        tb->addWidget(f);
        return l;
    };
    auto stretch = [tb] {
        auto* w = new QWidget;
        w->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        tb->addWidget(w);
    };

    // Klick-Länge: schnell erreichbar oben
    auto* lenLabel = new QLabel("Klick-Länge  ");
    lenLabel->setProperty("muted", true);
    tb->addWidget(lenLabel);
    auto* segLay = segment();
    lenGroup_ = new QButtonGroup(this);
    for (double v : { 2.0, 3.0, 5.0 }) {
        auto* b = new QToolButton;
        b->setText(QString("%1 s").arg(v));
        b->setCheckable(true);
        b->setProperty("len", v);
        lenGroup_->addButton(b);
        segLay->addWidget(b);
    }
    clipLen_ = new QDoubleSpinBox;
    clipLen_->setRange(0.5, 60);
    clipLen_->setSingleStep(0.5);
    clipLen_->setDecimals(1);
    clipLen_->setSuffix(" s");
    clipLen_->setToolTip("Länge eines Clips beim Klick in die Zeitleiste");
    tb->addWidget(clipLen_);
    connect(lenGroup_, &QButtonGroup::buttonClicked, this, [this](QAbstractButton* b) { clipLen_->setValue(b->property("len").toDouble()); });
    connect(clipLen_, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        project_.clipLength = v;
        for (auto* b : lenGroup_->buttons()) b->setChecked(std::abs(b->property("len").toDouble() - v) < 1e-9);
        QSettings().setValue("default/clipLength", v);
        timeline_->update();
    });
    stretch();

    // Umschalter Clip-/Film-Ansicht
    auto* viewGroup = new QActionGroup(this);
    actClipView_ = new QAction("Clip-Ansicht", this);
    actFilmView_ = new QAction("Film-Ansicht", this);
    connect(actClipView_, &QAction::triggered, this, [this] { setMode(Mode::Clip); });
    connect(actFilmView_, &QAction::triggered, this, [this] { setMode(Mode::Film); });
    actClipView_->setToolTip("Eine Datei mit ihren Clips: Klick in die Zeitleiste setzt einen Clip (Tab wechselt)");
    actFilmView_->setToolTip("Alle Clips nacheinander mit Übergängen und Musik – so wird exportiert (Tab wechselt)");
    auto* viewLay = segment();
    for (QAction* a : { actClipView_, actFilmView_ }) {
        a->setCheckable(true);
        viewGroup->addAction(a);
        auto* b = new QToolButton;
        b->setDefaultAction(a);
        viewLay->addWidget(b);
    }
    actClipView_->setChecked(true);
    stretch();

    auto* musicBtn = new QToolButton;
    musicBtn->setText("Musik");
    musicBtn->setToolTip("Freie Musik suchen (Openverse, Jamendo) oder eigene Datei; Beats werden erkannt");
    musicBtn->setPopupMode(QToolButton::InstantPopup);
    auto* musicMenu = new QMenu(musicBtn);
    musicMenu->addAction("Musik wählen …", this, &MainWindow::chooseMusic);
    musicMenu->addAction("Lautstärke / Ausblenden / Versatz …", this, [this] {
        if (!project_.music) {
            chooseMusic();
            if (!project_.music) return;
        }
        QDialog dlg(this);
        dlg.setWindowTitle("Musik-Einstellungen");
        auto* form = new QFormLayout(&dlg);
        auto* gain = new QSlider(Qt::Horizontal);
        gain->setRange(0, 100);
        gain->setValue(int(project_.music->gain * 100));
        form->addRow("Lautstärke", gain);
        auto* fade = new QDoubleSpinBox;
        fade->setRange(0, 10);
        fade->setSuffix(" s");
        fade->setValue(project_.music->fadeOut);
        form->addRow("Ausblenden am Ende", fade);
        auto* offset = new QDoubleSpinBox;
        offset->setRange(0, 3600);
        offset->setDecimals(2);
        offset->setSuffix(" s");
        offset->setValue(project_.music->offset);
        offset->setToolTip("Stelle im Musikstück, die auf den Filmanfang fällt");
        form->addRow("Einstieg im Stück", offset);
        auto* info = new QLabel(QString("%1%2%3").arg(project_.music->title).arg(project_.music->artist.isEmpty() ? "" : " – " + project_.music->artist).arg(project_.music->license.isEmpty() ? "" : "\nLizenz: " + project_.music->license));
        info->setWordWrap(true);
        form->addRow(info);
        auto* ok = new QPushButton("OK");
        form->addRow(ok);
        connect(ok, &QPushButton::clicked, &dlg, &QDialog::accept);
        if (dlg.exec() == QDialog::Accepted) {
            project_.music->gain = gain->value() / 100.0;
            project_.music->fadeOut = fade->value();
            project_.music->offset = offset->value();
            projectChanged(true);
        }
    });
    musicMenu->addAction("Musik entfernen", this, [this] {
        if (!project_.music) return;
        project_.music.reset();
        projectChanged(true);
    });
    musicBtn->setMenu(musicMenu);
    tb->addWidget(musicBtn);
    auto* exp = new QPushButton("Exportieren");
    exp->setProperty("primary", true);
    exp->setShortcut(QKeySequence("Ctrl+E"));
    exp->setToolTip("Film als MP4 exportieren – HLG/PQ/Dolby Vision/SDR, bis 4K (Strg+E)");
    connect(exp, &QPushButton::clicked, this, &MainWindow::showExport);
    tb->addWidget(exp);

    // Clip-Menü neben der Zeitanzeige
    clipBtn_->setText("Clip");
    clipBtn_->setToolTip("Clip setzen, teilen, verschieben, löschen; Auto-Schnitt");
    auto* clipMenu = new QMenu(clipBtn_);
    clipMenu->addAction("Clip am Abspielkopf setzen (C)", this, [this] { if (mode_ == Mode::Clip && !mediaId_.isEmpty()) clickCut(time_); });
    clipMenu->addAction("Clip am Abspielkopf teilen (S)", this, &MainWindow::splitClip);
    clipMenu->addAction("Clip nach vorn (Strg+←)", this, [this] { moveClip(-1); });
    clipMenu->addAction("Clip nach hinten (Strg+→)", this, [this] { moveClip(1); });
    clipMenu->addAction("Clip löschen (Entf)", this, [this] { if (!clipId_.isEmpty()) removeClip(clipId_); });
    clipMenu->addSeparator();
    clipMenu->addAction("Auto-Schnitt: Clips gleichmäßig über alle Dateien …", this, &MainWindow::autoCut);
    clipBtn_->setMenu(clipMenu);
}

QWidget* MainWindow::buildFilmSettings()
{
    // Vorgaben für den ganzen Film (je Clip rechts änderbar)
    auto* box = new QGroupBox("Film");
    auto* form = new QFormLayout(box);
    form->setContentsMargins(0, 0, 0, 0);
    aspect_ = new QComboBox;
    aspect_->setToolTip("Seitenverhältnis von Vorschau und fertigem Film (Hochformat ist Standard; der Blickwinkel gilt für die lange Kante)");
    aspect_->addItem("Hochformat 9:16", "9:16");
    aspect_->addItem("Hochformat 4:5", "4:5");
    aspect_->addItem("Quadrat 1:1", "1:1");
    aspect_->addItem("Querformat 16:9", "16:9");
    aspect_->addItem("Kino 2,35:1", "2.35:1");
    form->addRow("Format", aspect_);
    connect(aspect_, &QComboBox::currentIndexChanged, this, [this] {
        project_.exportSettings.aspect = aspect_->currentData().toString();
        QSettings().setValue("default/aspect", project_.exportSettings.aspect);
        viewer_->setAspect(aspectRatio());
        projectChanged(true);
    });
    stab_ = new QComboBox;
    stab_->setToolTip("Stabilisierung aus den Lagedaten der Kamera (Projektstandard; je Clip änderbar).\n"
                      "Horizont gerade, Richtung folgt: wie FlowState – Horizont bleibt waagerecht, der Blick folgt sanft der Bewegungsrichtung.\n"
                      "Richtung fest: Blick bleibt auf eine Himmelsrichtung fixiert (Hyperlapse).\n"
                      "Nur Horizont: nur Rollen/Neigen ausgleichen.");
    stab_->addItem("Horizont gerade, Richtung folgt", stabModeName(StabMode::HorizonFollow));
    stab_->addItem("Richtung fest", stabModeName(StabMode::DirectionLock));
    stab_->addItem("Nur Horizont", stabModeName(StabMode::HorizonOnly));
    stab_->addItem("Aus", stabModeName(StabMode::Off));
    form->addRow(new QLabel("Stabilisierung"));
    form->addRow(stab_);
    connect(stab_, &QComboBox::currentIndexChanged, this, [this] {
        project_.stabDefault = stabModeFromName(stab_->currentData().toString());
        projectChanged(true);
    });
    stabSmooth_ = new QDoubleSpinBox;
    stabSmooth_->setRange(0.2, 8.0);
    stabSmooth_->setSingleStep(0.2);
    stabSmooth_->setDecimals(1);
    stabSmooth_->setSuffix(" s");
    stabSmooth_->setToolTip("Glättung der Blickrichtung: größer = ruhiger, reagiert langsamer auf Kurven");
    form->addRow("Glättung", stabSmooth_);
    connect(stabSmooth_, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        project_.stabSmooth = v;
        projectChanged(true);
    });
    transition_ = new QComboBox;
    transition_->setToolTip("Standard-Übergang für neue Clips (je Clip in den Clip-Einstellungen änderbar)");
    const char* names[] = { "keiner", "ueberblenden", "schwarz", "weiss", "wischen-rechts", "zoom", "kreis", "schwenk" };
    const char* labels[] = { "Keiner", "Überblenden", "Über Schwarz", "Über Weiß", "Wischen", "Zoom", "Kreis", "Schwenk" };
    for (int i = 0; i < 8; ++i) transition_->addItem(labels[i], names[i]);
    form->addRow("Übergang", transition_);
    connect(transition_, &QComboBox::currentIndexChanged, this, [this] {
        project_.transitionDefault.type = transition_->currentData().toString();
        projectChanged(true);
    });
    beatSnap_ = new QCheckBox("Auf Beat schneiden");
    beatSnap_->setToolTip("Clipgrenzen auf die Beats der Musik rasten (Cliplänge auf ganze Beats)");
    form->addRow(beatSnap_);
    connect(beatSnap_, &QCheckBox::toggled, this, [this](bool on) {
        project_.beatSnap = on;
        projectChanged(true);
    });
    for (QComboBox* c : { aspect_, stab_, transition_ }) {
        c->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        c->setMinimumContentsLength(8);
        c->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }
    return box;
}

double MainWindow::aspectRatio() const
{
    return engine::aspectRatio(project_.exportSettings.aspect);
}

void MainWindow::applyProjectToUi()
{
    QSettings st;
    if (project_.path.isEmpty()) {
        project_.clipLength = st.value("default/clipLength", 3.0).toDouble();
        project_.exportSettings.aspect = st.value("default/aspect", "9:16").toString();
    }
    {
        QSignalBlocker b1(clipLen_), b2(aspect_), b3(stab_), b4(transition_);
        clipLen_->setValue(project_.clipLength);
        QSignalBlocker b5(beatSnap_), b6(stabSmooth_);
        beatSnap_->setChecked(project_.beatSnap);
        stabSmooth_->setValue(project_.stabSmooth);
        for (auto* b : lenGroup_->buttons()) b->setChecked(std::abs(b->property("len").toDouble() - project_.clipLength) < 1e-9);
        aspect_->setCurrentIndex(std::max(0, aspect_->findData(project_.exportSettings.aspect)));
        stab_->setCurrentIndex(std::max(0, stab_->findData(stabModeName(project_.stabDefault))));
        transition_->setCurrentIndex(std::max(0, transition_->findData(project_.transitionDefault.type)));
    }
    viewer_->setAspect(aspectRatio());
    viewer_->setProject(&project_, cacheDir_);
    timeline_->setProject(&project_);
    refreshMediaList();
    setWindowTitle((project_.path.isEmpty() ? "Neues Projekt" : QFileInfo(project_.path).fileName()) + (dirty_ ? " *" : "") + " – Video-App");
    actUndo_->setEnabled(!undo_.empty());
    actRedo_->setEnabled(!redo_.empty());
}

void MainWindow::refreshMediaList()
{
    QString cur = mediaId_;
    QSignalBlocker b(mediaList_);
    // vorhandene Icons behalten
    QMap<QString, QIcon> icons;
    for (int i = 0; i < mediaList_->count(); ++i) icons[mediaList_->item(i)->data(Qt::UserRole).toString()] = mediaList_->item(i)->icon();
    mediaList_->clear();
    for (const MediaItem& m : project_.media) {
        QString info = QString("%1 · %2 s · %3").arg(m.model.isEmpty() ? m.source : m.model).arg(m.duration, 0, 'f', 1).arg(m.kind == MediaKind::DualFisheye ? "360°" : m.kind == MediaKind::Equirect ? "Rundum" : "flach");
        bool importing = importProgress_.contains(m.id);
        if (!importing && m.proxyPath.isEmpty()) info = "Keine Vorschau-Datei";
        auto* it = new QListWidgetItem(m.name);
        it->setData(kInfoRole, info);
        it->setData(kProgressRole, importing ? importProgress_[m.id] : -1.0);
        it->setData(Qt::UserRole, m.id);
        it->setToolTip(m.path + "\n" + m.rigNote);
        if (icons.contains(m.id)) it->setIcon(icons[m.id]);
        mediaList_->addItem(it);
        if (m.id == cur) mediaList_->setCurrentItem(it);
    }
}

ViewState& MainWindow::freeView(const QString& mediaId)
{
    if (!freeViews_.contains(mediaId)) {
        ViewState v;
        v.fov = 110;
        v.kind = ViewKind::Auto;
        freeViews_[mediaId] = v;
    }
    return freeViews_[mediaId];
}

void MainWindow::selectMedia(const QString& id)
{
    if (mediaId_ == id) return;
    play(false);
    mediaId_ = id;
    time_ = 0;
    if (mode_ == Mode::Clip) {
        timeline_->setMedia(id);
        // ersten Clip des Mediums vorwählen
        clipId_.clear();
        for (const Clip& c : project_.clips)
            if (c.mediaId == id) { clipId_ = c.id; break; }
        timeline_->setSelectedClip(clipId_);
        clipPanel_->setClip(&project_, currentClip(), 0);
    }
    render();
    updateTimeLabel();
}

void MainWindow::selectClip(const QString& id, bool seekToClip)
{
    clipId_ = id;
    timeline_->setSelectedClip(id);
    Clip* c = currentClip();
    if (!c) {
        clipPanel_->setClip(&project_, nullptr, 0);
        render();
        return;
    }
    if (mode_ == Mode::Clip && c->mediaId != mediaId_) {
        mediaId_ = c->mediaId;
        timeline_->setMedia(mediaId_);
        refreshMediaList();
    }
    if (seekToClip) {
        if (mode_ == Mode::Clip) time_ = c->start;
        else time_ = project_.clipFilmStart(size_t(indexOfClip(id)));
    }
    double ct = mode_ == Mode::Clip ? std::clamp(c->outAtSrc(time_ - c->start), 0.0, c->outLength()) : std::clamp(time_ - project_.clipFilmStart(size_t(indexOfClip(id))), 0.0, c->outLength());
    clipPanel_->setClip(&project_, c, ct);
    render();
    updateTimeLabel();
}

Keyframe* MainWindow::editableKeyframe(double& clipTime)
{
    // Clip, dessen Blick gerade bearbeitet wird: Clip-Ansicht = gewählter Clip, wenn der Abspielkopf darin steht;
    // Film-Ansicht = Clip unter dem Abspielkopf. Keyframe an der aktuellen Zeit (±0,05 s), sonst neu angelegt.
    Clip* c = nullptr;
    if (mode_ == Mode::Film) {
        int idx = currentClipIndex();
        if (idx < 0) return nullptr;
        c = &project_.clips[size_t(idx)];
        clipTime = time_ - project_.clipFilmStart(size_t(idx));
    } else {
        c = currentClip();
        if (!c || time_ < c->start || time_ > c->end) return nullptr;
        clipTime = c->outAtSrc(time_ - c->start);
    }
    for (Keyframe& e : c->keyframes)
        if (std::abs(e.t - clipTime) < 0.05) return &e;
    if (c->keyframes.size() == 1) return &c->keyframes[0];
    ViewState v = c->viewAtClipTime(clipTime);
    Keyframe nk;
    nk.t = clipTime;
    nk.yaw = v.yaw; nk.pitch = v.pitch; nk.roll = v.roll; nk.fov = v.fov; nk.kind = v.kind;
    c->keyframes.push_back(nk);
    std::sort(c->keyframes.begin(), c->keyframes.end(), [](const Keyframe& a, const Keyframe& b) { return a.t < b.t; });
    for (Keyframe& e : c->keyframes)
        if (std::abs(e.t - clipTime) < 0.05) return &e;
    return nullptr;
}

Clip* MainWindow::currentClip()
{
    return clipId_.isEmpty() ? nullptr : project_.clipById(clipId_);
}

int MainWindow::indexOfClip(const QString& id) const
{
    for (size_t i = 0; i < project_.clips.size(); ++i)
        if (project_.clips[i].id == id) return int(i);
    return -1;
}

int MainWindow::currentClipIndex() const
{
    if (mode_ == Mode::Film) {
        // Clip unter dem Abspielkopf
        for (size_t i = 0; i < project_.clips.size(); ++i) {
            double s = project_.clipFilmStart(i);
            if (time_ >= s && time_ < s + project_.clips[i].outLength()) return int(i);
        }
        if (!project_.clips.empty() && time_ >= project_.filmDuration()) return int(project_.clips.size()) - 1;
        return -1;
    }
    for (size_t i = 0; i < project_.clips.size(); ++i)
        if (project_.clips[i].id == clipId_) return int(i);
    return -1;
}

void MainWindow::setMode(Mode m)
{
    if (mode_ == m) return;
    play(false);
    mode_ = m;
    actClipView_->setChecked(m == Mode::Clip);
    actFilmView_->setChecked(m == Mode::Film);
    if (m == Mode::Film) {
        timeline_->setMode(Timeline::Mode::Film);
        time_ = indexOfClip(clipId_) >= 0 ? project_.clipFilmStart(size_t(indexOfClip(clipId_))) : 0;
    } else {
        timeline_->setMode(Timeline::Mode::Clip);
        Clip* c = currentClip();
        if (c) {
            mediaId_ = c->mediaId;
            time_ = c->start;
        }
        timeline_->setMedia(mediaId_);
        refreshMediaList();
    }
    timeline_->setSelectedClip(clipId_);
    if (Clip* c = currentClip()) clipPanel_->setClip(&project_, c, 0);
    render();
    updateTimeLabel();
}

void MainWindow::seek(double t)
{
    time_ = std::max(0.0, t);
    if (mode_ == Mode::Film) {
        time_ = std::min(time_, project_.filmDuration());
        int idx = currentClipIndex();
        if (idx >= 0 && project_.clips[size_t(idx)].id != clipId_) {
            clipId_ = project_.clips[size_t(idx)].id;
            timeline_->setSelectedClip(clipId_);
            clipPanel_->setClip(&project_, currentClip(), time_ - project_.clipFilmStart(size_t(idx)));
        } else if (idx >= 0) {
            clipPanel_->setClipTime(time_ - project_.clipFilmStart(size_t(idx)));
        }
    } else {
        const MediaItem* m = project_.mediaById(mediaId_);
        if (m) time_ = std::min(time_, m->duration);
        if (Clip* c = currentClip())
            if (time_ >= c->start && time_ <= c->end) clipPanel_->setClipTime(c->outAtSrc(time_ - c->start));
    }
    timeline_->setTime(time_);
    render();
    updateTimeLabel();
}

void MainWindow::render()
{
    if (mode_ == Mode::Film) {
        if (project_.clips.empty()) viewer_->showNothing();
        else viewer_->showFilm(time_);
    } else {
        if (mediaId_.isEmpty()) {
            viewer_->showNothing();
        } else {
            Clip* c = currentClip();
            if (c && c->mediaId == mediaId_ && time_ >= c->start && time_ <= c->end) {
                viewer_->showClip(indexOfClip(clipId_), c->outAtSrc(time_ - c->start));
            } else {
                viewer_->showMedia(mediaId_, time_, freeView(mediaId_), project_.stabDefault != StabMode::Off);
            }
        }
    }
    if (!viewer_->lastError().isEmpty()) status_->setText(viewer_->lastError());
}

void MainWindow::updateTimeLabel()
{
    double total = mode_ == Mode::Film ? project_.filmDuration() : (project_.mediaById(mediaId_) ? project_.mediaById(mediaId_)->duration : 0);
    timeLabel_->setText(fmtTime(time_) + " / " + fmtTime(total));
}

void MainWindow::play(bool on)
{
    if (on == playing_) return;
    playing_ = on;
    showPlaying(on);
    if (on) {
        if (mode_ == Mode::Film && time_ >= project_.filmDuration() - 0.05) time_ = 0;
        playStartMs_ = QDateTime::currentMSecsSinceEpoch();
        playStartTime_ = time_;
        if (sound_->isChecked() && audio_->available()) {
            if (mode_ == Mode::Film) {
                // gemischter Film-Ton (bei unverändertem Projekt aus dem Zwischenspeicher), sonst im Hintergrund mischen
                QByteArray key = lastSnapshot_;
                if (key != filmMixKey_ || filmMix_.samples.empty()) {
                    playing_ = false;
                    showPlaying(false);
                    status_->setText("Ton wird gemischt …");
                    Project copy = project_;
                    auto* watcher = new QFutureWatcher<media::AudioBuffer>(this);
                    connect(watcher, &QFutureWatcher<media::AudioBuffer>::finished, this, [this, watcher, key] {
                        filmMix_ = watcher->result();
                        filmMixKey_ = key;
                        watcher->deleteLater();
                        status_->setText("Bereit.");
                        if (mode_ == Mode::Film && !playing_) play(true);
                    });
                    watcher->setFuture(QtConcurrent::run([copy] { return engine::mixFilmAudio(copy, 48000); }));
                    return;
                }
                audio_->setProvider([this](double start, double len, std::vector<float>& out) {
                    size_t f0 = size_t(std::max(0.0, start) * 48000), n = size_t(len * 48000);
                    size_t total = filmMix_.frames();
                    if (f0 >= total) return false;
                    n = std::min(n, total - f0);
                    out.assign(filmMix_.samples.begin() + long(f0 * 2), filmMix_.samples.begin() + long((f0 + n) * 2));
                    return true;
                });
            } else {
                const MediaItem* m = project_.mediaById(mediaId_);
                if (m && m->audioIndex >= 0) {
                    QString path = m->path;
                    int idx = m->audioIndex;
                    double dur = m->duration;
                    audio_->setProvider([path, idx, dur](double start, double len, std::vector<float>& out) {
                        if (start >= dur) return false;
                        media::AudioBuffer buf;
                        if (!media::decodeAudio(path.toStdString(), idx, 48000, 2, buf, start, len)) return false;
                        out = std::move(buf.samples);
                        return !out.empty();
                    });
                } else {
                    audio_->setProvider(nullptr);
                }
            }
            audio_->start(time_);
        }
        timer_.start(33);
    } else {
        timer_.stop();
        audio_->stop();
    }
}

void MainWindow::tick()
{
    double t = audio_->playing() ? audio_->position() : playStartTime_ + (QDateTime::currentMSecsSinceEpoch() - playStartMs_) / 1000.0;
    double end = mode_ == Mode::Film ? project_.filmDuration() : (project_.mediaById(mediaId_) ? project_.mediaById(mediaId_)->duration : 0);
    if (t >= end) {
        seek(end);
        play(false);
        return;
    }
    seek(t);
}

void MainWindow::clickCut(double t)
{
    if (!project_.mediaById(mediaId_)) return;
    play(false);
    // Blick des neuen Clips = die freie Ansicht (was man sieht, bekommt man)
    Clip* c = va::clickCut(project_, mediaId_, t, &freeView(mediaId_));
    if (!c) return;
    QString id = c->id;
    projectChanged(true);
    selectClip(id, false);
    seek(t);
}

void MainWindow::removeClip(const QString& id)
{
    auto it = std::find_if(project_.clips.begin(), project_.clips.end(), [&](const Clip& c) { return c.id == id; });
    if (it == project_.clips.end()) return;
    project_.clips.erase(it);
    clipId_.clear();
    timeline_->setSelectedClip(QString());
    clipPanel_->setClip(&project_, nullptr, 0);
    projectChanged(true);
    render();
}

void MainWindow::removeMedia(const QString& id)
{
    bool used = std::any_of(project_.clips.begin(), project_.clips.end(), [&](const Clip& c) { return c.mediaId == id; });
    if (used && QMessageBox::question(this, "Datei entfernen", "Die Datei wird in Clips verwendet. Clips mit entfernen?") != QMessageBox::Yes) return;
    project_.clips.erase(std::remove_if(project_.clips.begin(), project_.clips.end(), [&](const Clip& c) { return c.mediaId == id; }), project_.clips.end());
    project_.media.erase(std::remove_if(project_.media.begin(), project_.media.end(), [&](const MediaItem& m) { return m.id == id; }), project_.media.end());
    if (mediaId_ == id) {
        mediaId_.clear();
        clipId_.clear();
        timeline_->setMedia(QString());
        clipPanel_->setClip(&project_, nullptr, 0);
    }
    timeline_->clearThumbnails(id);
    refreshMediaList();
    projectChanged(true);
    render();
}

void MainWindow::projectChanged(bool finished)
{
    dirty_ = true;
    timeline_->update();
    if (finished) pushUndo();
    setWindowTitle((project_.path.isEmpty() ? "Neues Projekt" : QFileInfo(project_.path).fileName()) + " * – Video-App");
    render();
}

void MainWindow::pushUndo()
{
    QByteArray snap = QJsonDocument(project_.toJson()).toJson(QJsonDocument::Compact);
    if (snap == lastSnapshot_) return;
    undo_.push_back(lastSnapshot_);
    if (undo_.size() > 100) undo_.pop_front();
    redo_.clear();
    lastSnapshot_ = snap;
    actUndo_->setEnabled(true);
    actRedo_->setEnabled(false);
}

void MainWindow::restore(const QByteArray& json)
{
    QString path = project_.path;
    project_ = Project::fromJson(QJsonDocument::fromJson(json).object());
    project_.path = path;
    lastSnapshot_ = json;
    if (!project_.mediaById(mediaId_)) mediaId_.clear();
    if (!project_.clipById(clipId_)) clipId_.clear();
    dirty_ = true;
    applyProjectToUi();
    timeline_->setMedia(mediaId_);
    timeline_->setSelectedClip(clipId_);
    clipPanel_->setClip(&project_, currentClip(), 0);
    seek(time_);
}

void MainWindow::undo()
{
    if (undo_.empty()) return;
    redo_.push_back(lastSnapshot_);
    QByteArray s = undo_.back();
    undo_.pop_back();
    restore(s);
    actUndo_->setEnabled(!undo_.empty());
    actRedo_->setEnabled(true);
}

void MainWindow::redo()
{
    if (redo_.empty()) return;
    undo_.push_back(lastSnapshot_);
    QByteArray s = redo_.back();
    redo_.pop_back();
    restore(s);
    actRedo_->setEnabled(!redo_.empty());
    actUndo_->setEnabled(true);
}

void MainWindow::newProject()
{
    if (!maybeSave()) return;
    play(false);
    importer_->cancel();
    project_ = Project();
    mediaId_.clear();
    clipId_.clear();
    time_ = 0;
    undo_.clear();
    redo_.clear();
    dirty_ = false;
    freeViews_.clear();
    importProgress_.clear();
    lastSnapshot_ = QJsonDocument(project_.toJson()).toJson(QJsonDocument::Compact);
    timeline_->setMedia(QString());
    timeline_->setSelectedClip(QString());
    clipPanel_->setClip(&project_, nullptr, 0);
    setMode(Mode::Clip);
    applyProjectToUi();
    render();
    updateTimeLabel();
}

void MainWindow::openProject(const QString& path)
{
    QString err;
    auto p = Project::load(path, &err);
    if (!p) {
        QMessageBox::warning(this, "Projekt öffnen", "Konnte nicht geöffnet werden:\n" + err);
        return;
    }
    play(false);
    importer_->cancel();
    project_ = *p;
    project_.path = path;
    QSettings().setValue("project/dir", QFileInfo(path).absolutePath());
    addRecent(path);
    mediaId_.clear();
    clipId_.clear();
    time_ = 0;
    undo_.clear();
    redo_.clear();
    dirty_ = false;
    freeViews_.clear();
    lastSnapshot_ = QJsonDocument(project_.toJson()).toJson(QJsonDocument::Compact);
    // Vorschau-Dateien prüfen, fehlende neu erzeugen
    for (MediaItem& m : project_.media) {
        QString proxy = engine::proxyPathFor(m, cacheDir_, SettingsDialog::proxyLensSize());
        if (QFileInfo::exists(proxy)) {
            m.proxyPath = proxy;
            importer_->enqueueThumbnails(m);
            startStitchedThumbnails(m.id);
        } else if (QFileInfo::exists(m.path)) {
            m.proxyPath.clear();
            importProgress_[m.id] = 0;
            importer_->enqueue({ m.path });
        }
    }
    applyProjectToUi();
    if (project_.music && project_.music->beats.empty()) analyzeMusic();
    mode_ = Mode::Clip;
    actClipView_->setChecked(true);
    timeline_->setMode(Timeline::Mode::Clip);
    if (!project_.media.empty()) selectMedia(project_.media[0].id);
    if (!project_.clips.empty()) setMode(Mode::Film);
    render();
    updateTimeLabel();
}

bool MainWindow::saveProject(bool saveAs)
{
    QString path = project_.path;
    if (saveAs || path.isEmpty()) {
        QSettings st;
        path = QFileDialog::getSaveFileName(this, "Projekt speichern", st.value("project/dir").toString(), "Video-App-Projekt (*.vaprojekt)");
        if (path.isEmpty()) return false;
        if (!path.endsWith(".vaprojekt")) path += ".vaprojekt";
        st.setValue("project/dir", QFileInfo(path).absolutePath());
    }
    QString err;
    if (!project_.save(path, &err)) {
        QMessageBox::warning(this, "Speichern", err);
        return false;
    }
    project_.path = path;
    dirty_ = false;
    addRecent(path);
    QFile::remove(path + "~");
    setWindowTitle(QFileInfo(path).fileName() + " – Video-App");
    status_->setText("Gespeichert: " + path);
    return true;
}

bool MainWindow::maybeSave()
{
    if (!dirty_ || (project_.media.empty() && project_.clips.empty())) return true;
    auto r = QMessageBox::question(this, "Projekt", "Änderungen speichern?", QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel);
    if (r == QMessageBox::Cancel) return false;
    if (r == QMessageBox::Yes) return saveProject(false);
    return true;
}

void MainWindow::chooseMusic()
{
    play(false);
    MusicDialog dlg(cacheDir_, this);
    if (dlg.exec() != QDialog::Accepted || dlg.result().path.isEmpty()) return;
    MusicTrack m = dlg.result();
    if (project_.music) {
        m.gain = project_.music->gain;
        m.fadeOut = project_.music->fadeOut;
    }
    project_.music = m;
    projectChanged(true);
    analyzeMusic();
}

void MainWindow::analyzeMusic()
{
    if (!project_.music) return;
    QString path = project_.music->path;
    status_->setText("Beats werden erkannt: " + project_.music->title + " …");
    auto* watcher = new QFutureWatcher<beats::Result>(this);
    connect(watcher, &QFutureWatcher<beats::Result>::finished, this, [this, watcher, path] {
        beats::Result r = watcher->result();
        watcher->deleteLater();
        if (!project_.music || project_.music->path != path) return;
        project_.music->bpm = r.bpm;
        project_.music->beats = r.beats;
        // Musik so legen, dass der erste Beat auf den Filmanfang fällt
        if (!r.beats.empty()) project_.music->offset = r.beats.front();
        status_->setText(r.bpm > 0 ? QString("Musik: %1 – %2 BPM, %3 Beats").arg(project_.music->title).arg(r.bpm, 0, 'f', 1).arg(r.beats.size()) : "Musik: kein Beat erkannt");
        projectChanged(true);
    });
    watcher->setFuture(QtConcurrent::run([path] {
        media::AudioBuffer buf;
        beats::Result r;
        if (!media::decodeAudio(path.toStdString(), -1, 22050, 1, buf)) return r;
        return beats::analyze(buf.samples, 22050);
    }));
}

void MainWindow::showExport()
{
    if (project_.clips.empty()) {
        QMessageBox::information(this, "Export", "Noch keine Clips – klicke in die Zeitleiste, um Clips zu setzen.");
        return;
    }
    play(false);
    ExportDialog dlg(project_, cacheDir_, this);
    dlg.exec();
    ExportSettings s = dlg.settings();
    if (s.aspect != project_.exportSettings.aspect || s.format != project_.exportSettings.format || s.longEdge != project_.exportSettings.longEdge || s.quality != project_.exportSettings.quality) {
        project_.exportSettings = s;
        applyProjectToUi();
        projectChanged(true);
    }
}

void MainWindow::selfTest(const QString& outPrefix)
{
    // läuft, sobald der Import durch ist
    connect(importer_, &Importer::queueEmpty, this, [this, outPrefix] {
      QTimer::singleShot(6000, this, [this, outPrefix] {
        if (mediaId_.isEmpty()) {
            qWarning("Selbsttest: kein Medium");
            qApp->exit(2);
            return;
        }
        seek(2.5);
        grab().save(outPrefix + "_1_clipansicht.png");
        clickCut(2.5);
        clickCut(6.0);
        grab().save(outPrefix + "_2_clips.png");
        // Motivverfolgung am ersten Clip: Motiv etwas über der Bildmitte
        if (!project_.clips.empty()) {
            selectClip(project_.clips[0].id, true);
            seek(project_.clips[0].start + 0.5);
            QRect r = viewer_->imageRect();
            trackMode_ = true;
            trackSubject(QPoint(r.center().x(), r.top() + r.height() * 0.45));
            qInfo("Selbsttest: Motivverfolgung → %d Keyframes", int(project_.clips[0].keyframes.size()));
            seek(project_.clips[0].end - 0.2);
            grab().save(outPrefix + "_2b_verfolgt.png");
        }
        setMode(Mode::Film);
        seek(1.0);
        grab().save(outPrefix + "_3_film.png");
        seek(project_.clipFilmStart(1) - 0.2);
        grab().save(outPrefix + "_4_uebergang.png");
        QString err;
        project_.save(outPrefix + ".vaprojekt", &err);
        qApp->exit(viewer_->lastError().isEmpty() ? 0 : 3);
      });
    });
}

void MainWindow::trackSubject(const QPoint& pos)
{
    trackMode_ = false;
    viewer_->setCursor(Qt::ArrowCursor);
    Clip* c = currentClip();
    if (!c) return;
    int idx = indexOfClip(clipId_);
    if (idx < 0) return;
    double ct = mode_ == Mode::Film ? std::clamp(time_ - project_.clipFilmStart(size_t(idx)), 0.0, c->outLength()) : std::clamp(c->outAtSrc(time_ - c->start), 0.0, c->outLength());
    ViewState view = c->viewAtClipTime(ct);
    const MediaItem* m = project_.mediaById(c->mediaId);
    bool flat = m && m->kind == MediaKind::Flat;
    const int W = 1024, H = 512; // Rundumbild fürs Verfolgen (0,35° je Pixel – auch kleine Motive)
    double lon, lat;
    if (flat) {
        // flache Quelle: Ausschnitt = Verschieben/Zoomen im Bild (Schwenk = yaw/180 der Breite, Neigung = −pitch/180)
        QRect r = viewer_->imageRect();
        if (!r.contains(pos)) {
            status_->setText("Bitte ins Bild klicken.");
            return;
        }
        double nx = (pos.x() - r.left()) / double(r.width()) * 2.0 - 1.0, ny = (pos.y() - r.top()) / double(r.height()) * 2.0 - 1.0;
        double zoom = std::clamp(view.fov / 90.0, 0.1, 1.0);
        double u = 0.5 + nx * 0.5 * zoom + view.yaw / 180.0, v = 0.5 + ny * 0.5 * zoom - view.pitch / 180.0;
        lon = (u - 0.5) * 360.0;
        lat = (0.5 - v) * 180.0;
    } else {
        dvec3 d;
        if (!viewer_->directionAt(pos, view, d)) {
            status_->setText("Bitte ins Bild klicken.");
            return;
        }
        lon = std::atan2(d.x, d.z) * R2D;
        lat = -std::asin(std::clamp(d.y, -1.0, 1.0)) * R2D;
    }
    double x = track::xOfLon(lon, W), y = track::yOfLat(lat, H);
    status_->setText("Motiv wird verfolgt …");
    qApp->processEvents();
    double fps = m && m->fps > 0 ? m->fps : 30;
    double step = 1.0 / fps;
    double outLen = c->outLength();
    // Startbild
    std::vector<uint8_t> img = viewer_->renderClipGray(idx, ct, W, H);
    if (img.empty()) {
        status_->setText("Motivverfolgung: Bild konnte nicht gerendert werden.");
        return;
    }
    track::Patch patch = track::takePatch(img, W, H, x, y, 32);
    std::map<int, std::pair<double, double>> pathLonLat; // Bildindex → (lon, lat)
    int k0 = int(std::lround(ct / step));
    pathLonLat[k0] = { lon, lat };
    // vorwärts, dann rückwärts
    for (int dir : { 1, -1 }) {
        double px = x, py = y;
        track::Patch pt = patch;
        int lost = 0;
        for (int k = k0 + dir; k >= 0 && k * step <= outLen + 1e-6; k += dir) {
            double t = k * step;
            img = viewer_->renderClipGray(idx, t, W, H);
            if (img.empty()) break;
            double nx, ny, score;
            if (!track::match(img, W, H, pt, px, py, 28, nx, ny, score)) {
                if (++lost > 5) break;
                continue; // Position halten
            }
            lost = 0;
            px = nx;
            py = ny;
            track::adapt(pt, img, W, H, px, py, 0.1);
            pathLonLat[k] = { track::lonDeg(px, W), track::latDeg(py, H) };
            if ((k % 10) == 0) {
                status_->setText(QString("Motiv wird verfolgt … %1 s").arg(t, 0, 'f', 1));
                qApp->processEvents();
            }
        }
    }
    if (pathLonLat.size() < 2) {
        status_->setText("Motivverfolgung: Motiv nicht gefunden.");
        return;
    }
    // geglättete Keyframes alle 0,2 s (Länge zyklisch glätten)
    std::vector<Keyframe> keys;
    int every = std::max(1, int(std::lround(0.2 / step)));
    int half = std::max(1, int(std::lround(0.15 / step)));
    for (auto it = pathLonLat.begin(); it != pathLonLat.end(); ++it) {
        int k = it->first;
        if (k != pathLonLat.begin()->first && k != pathLonLat.rbegin()->first && (k % every) != 0) continue;
        double sx = 0, sz = 0, slat = 0;
        int n = 0;
        for (int j = k - half; j <= k + half; ++j) {
            auto jt = pathLonLat.find(j);
            if (jt == pathLonLat.end()) continue;
            sx += std::sin(jt->second.first * D2R);
            sz += std::cos(jt->second.first * D2R);
            slat += jt->second.second;
            ++n;
        }
        if (!n) continue;
        Keyframe kf;
        kf.t = k * step;
        kf.yaw = std::atan2(sx, sz) * R2D;
        if (flat) kf.yaw *= 0.5; // flache Quelle: Schwenk = Bildverschiebung (yaw/180 der Breite)
        kf.pitch = slat / n;
        kf.roll = view.roll;
        kf.fov = view.fov;
        kf.kind = view.kind;
        kf.easing = "linear";
        keys.push_back(kf);
    }
    if (keys.empty()) return;
    c->keyframes = keys;
    clipPanel_->syncFromClip();
    status_->setText(QString("Motivverfolgung: %1 Keyframes gesetzt.").arg(keys.size()));
    projectChanged(true);
}

void MainWindow::splitClip()
{
    Clip* c = currentClip();
    if (!c) return;
    int idx = indexOfClip(clipId_);
    double srcT;
    if (mode_ == Mode::Film) {
        double ct = time_ - project_.clipFilmStart(size_t(idx));
        srcT = c->start + c->srcAtOut(ct);
    } else {
        srcT = time_;
    }
    if (srcT <= c->start + 0.2 || srcT >= c->end - 0.2) {
        status_->setText("Zum Teilen den Abspielkopf in den Clip setzen (mindestens 0,2 s vom Rand).");
        return;
    }
    Clip second = *c;
    second.id = newId();
    second.start = srcT;
    double cutOut = c->outAtSrc(srcT - c->start);
    c->end = srcT;
    // Keyframes aufteilen (Zeiten relativ zum neuen Anfang)
    std::vector<Keyframe> a, b;
    for (const Keyframe& k : c->keyframes) (k.t <= cutOut ? a : b).push_back(k);
    ViewState atCut = c->viewAtClipTime(cutOut);
    Keyframe kc;
    kc.yaw = atCut.yaw; kc.pitch = atCut.pitch; kc.roll = atCut.roll; kc.fov = atCut.fov; kc.kind = atCut.kind;
    kc.t = cutOut;
    if (a.empty() || std::abs(a.back().t - cutOut) > 0.01) a.push_back(kc);
    for (Keyframe& k : b) k.t -= cutOut;
    Keyframe kb = kc;
    kb.t = 0;
    if (b.empty() || b.front().t > 0.01) b.insert(b.begin(), kb);
    c->keyframes = a;
    second.keyframes = b;
    // Tempo-Rampe aufteilen
    if (!c->speedRamp.empty()) {
        std::vector<std::pair<double, double>> ra, rb;
        double rel = srcT - c->start;
        double spCut = c->speedAtSrc(rel);
        for (const auto& e : c->speedRamp) (e.first <= rel ? ra : rb).push_back(e);
        ra.emplace_back(rel, spCut);
        rb.insert(rb.begin(), { 0.0, spCut });
        for (auto& e : rb) e.first -= rel;
        c->speedRamp = ra;
        second.speedRamp = rb;
    }
    project_.clips.insert(project_.clips.begin() + idx + 1, second);
    projectChanged(true);
    timeline_->update();
}

void MainWindow::moveClip(int delta)
{
    int idx = indexOfClip(clipId_);
    if (idx < 0) return;
    int to = idx + delta;
    if (to < 0 || to >= int(project_.clips.size())) return;
    std::swap(project_.clips[size_t(idx)], project_.clips[size_t(to)]);
    projectChanged(true);
    if (mode_ == Mode::Film) seek(project_.clipFilmStart(size_t(to)));
}

void MainWindow::autoCut()
{
    if (project_.media.empty()) return;
    play(false);
    QDialog dlg(this);
    dlg.setWindowTitle("Auto-Schnitt");
    auto* form = new QFormLayout(&dlg);
    auto* target = new QDoubleSpinBox;
    target->setRange(5, 600);
    target->setSuffix(" s");
    double musicLen = 0;
    if (project_.music && !project_.music->beats.empty()) musicLen = project_.music->beats.back() - project_.music->offset;
    target->setValue(musicLen > 5 ? std::min(musicLen, 120.0) : 30.0);
    form->addRow("Ziel-Dauer des Films", target);
    auto* len = new QDoubleSpinBox;
    len->setRange(0.5, 30);
    len->setSuffix(" s");
    len->setValue(project_.clipLength);
    form->addRow("Länge je Clip", len);
    auto* keep = new QCheckBox("vorhandene Clips behalten");
    keep->setChecked(false);
    form->addRow("", keep);
    auto* ok = new QPushButton("Clips erzeugen");
    form->addRow(ok);
    connect(ok, &QPushButton::clicked, &dlg, &QDialog::accept);
    if (dlg.exec() != QDialog::Accepted) return;
    if (!keep->isChecked()) project_.clips.clear();
    double total = 0;
    for (const MediaItem& m : project_.media) total += m.duration;
    if (total <= 0) return;
    project_.clipLength = len->value();
    {
        QSignalBlocker b(clipLen_);
        clipLen_->setValue(project_.clipLength);
    }
    int n = std::max(1, int(std::lround(target->value() / project_.clipLength)));
    ViewState view;
    view.fov = 110;
    view.kind = ViewKind::Auto;
    // Clips gleichmäßig über die Gesamtdauer aller Dateien verteilen (in Dateireihenfolge)
    for (int i = 0; i < n; ++i) {
        double pos = (i + 0.5) / n * total;
        double acc = 0;
        for (const MediaItem& m : project_.media) {
            if (pos < acc + m.duration) {
                va::clickCut(project_, m.id, pos - acc, &view);
                break;
            }
            acc += m.duration;
        }
    }
    projectChanged(true);
    setMode(Mode::Film);
    seek(0);
    status_->setText(QString("Auto-Schnitt: %1 Clips, %2 s").arg(project_.clips.size()).arg(project_.filmDuration(), 0, 'f', 1));
}

void MainWindow::addRecent(const QString& path)
{
    QSettings st;
    QStringList list = st.value("project/recent").toStringList();
    list.removeAll(path);
    list.prepend(path);
    while (list.size() > 8) list.removeLast();
    st.setValue("project/recent", list);
    rebuildRecentMenu();
}

void MainWindow::rebuildRecentMenu()
{
    if (!recentMenu_) return;
    recentMenu_->clear();
    QStringList list = QSettings().value("project/recent").toStringList();
    for (const QString& p : list) {
        if (!QFileInfo::exists(p)) continue;
        recentMenu_->addAction(QFileInfo(p).fileName(), this, [this, p] {
            if (maybeSave()) openProject(p);
        });
    }
    if (recentMenu_->isEmpty()) recentMenu_->addAction("(keine)")->setEnabled(false);
}

void MainWindow::autosave()
{
    // Sicherungskopie neben dem Projekt (bzw. im Zwischenordner, solange das Projekt keinen Namen hat)
    if (!dirty_ || (project_.media.empty() && project_.clips.empty())) return;
    QString path = project_.path.isEmpty() ? cacheDir_ + "/autosave.vaprojekt" : project_.path + "~";
    project_.save(path);
}

void MainWindow::showKeys()
{
    QMessageBox::information(this, "Tasten",
        "Leertaste  Abspielen / Pause\n"
        "← / →  ein Bild zurück / vor (mit Umschalt: 1 s)\n"
        "Pos1 / Ende  Anfang / Ende\n"
        "C  Clip am Abspielkopf setzen\n"
        "S  Clip am Abspielkopf teilen\n"
        "Strg+← / Strg+→  Clip nach vorn / hinten\n"
        "Entf  Clip löschen\n"
        "Tab  Clip-Ansicht / Film-Ansicht\n"
        "Strg+Z / Strg+Y  Rückgängig / Wiederholen\n"
        "Strg+S / Strg+O / Strg+N  Speichern / Öffnen / Neu\n"
        "Strg+E  Exportieren\n"
        "Strg+Mausrad  Zeitleiste zoomen · Umschalt+Ziehen  Zeitleiste verschieben\n"
        "Im Bild: Ziehen = Blickrichtung, Mausrad = Sichtfeld\n"
        "Esc  Motivverfolgung abbrechen");
}

void MainWindow::startStitchedThumbnails(const QString& mediaId)
{
    const MediaItem* m = project_.mediaById(mediaId);
    if (!m || m->kind != MediaKind::DualFisheye) return;
    ThumbJob j;
    j.mediaId = mediaId;
    j.count = std::clamp(int(m->duration / 2.0), 8, 120);
    j.interval = m->duration / j.count;
    thumbJobs_.push_back(j);
    if (!thumbTimer_.isActive()) thumbTimer_.start();
}

void MainWindow::stitchNextThumbnail()
{
    if (thumbJobs_.empty()) {
        thumbTimer_.stop();
        return;
    }
    if (playing_ || !viewer_->ready()) return; // Wiedergabe nicht ausbremsen; GL muss bereit sein
    ThumbJob& j = thumbJobs_.front();
    if (!project_.mediaById(j.mediaId)) {
        thumbJobs_.pop_front();
        return;
    }
    double t = (j.next + 0.5) * j.interval;
    QImage img = viewer_->renderThumbnail(j.mediaId, t, 192, 108);
    if (img.isNull()) {
        thumbJobs_.pop_front();
        return;
    }
    j.images.push_back(img);
    ++j.next;
    if (j.next >= j.count) {
        Thumbnails th;
        th.mediaId = j.mediaId;
        th.interval = j.interval;
        th.images = j.images;
        timeline_->setThumbnails(th);
        for (int i = 0; i < mediaList_->count(); ++i)
            if (mediaList_->item(i)->data(Qt::UserRole).toString() == th.mediaId) mediaList_->item(i)->setIcon(QIcon(QPixmap::fromImage(th.images[th.images.size() / 2])));
        thumbJobs_.pop_front();
    }
}

void MainWindow::importFiles(const QStringList& paths)
{
    QStringList ok;
    for (const QString& p : paths) {
        QString ext = QFileInfo(p).suffix().toLower();
        if (ext == "vaprojekt") {
            if (maybeSave()) openProject(p);
            continue;
        }
        if (QStringList { "insv", "osv", "mp4", "mov", "m4v", "mkv" }.contains(ext)) ok << p;
    }
    if (ok.isEmpty()) return;
    status_->setText(QString("%1 Datei(en) werden importiert …").arg(ok.size()));
    importer_->enqueue(ok);
}

void MainWindow::dragEnterEvent(QDragEnterEvent* e)
{
    if (e->mimeData()->hasUrls()) e->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent* e)
{
    QStringList files;
    for (const QUrl& u : e->mimeData()->urls())
        if (u.isLocalFile()) files << u.toLocalFile();
    importFiles(files);
}

void MainWindow::keyPressEvent(QKeyEvent* e)
{
    double fps = 30;
    if (const MediaItem* m = project_.mediaById(mediaId_)) fps = m->fps > 0 ? m->fps : 30;
    switch (e->key()) {
    case Qt::Key_Left:
        if (e->modifiers() & Qt::ControlModifier) { moveClip(-1); return; }
        play(false); seek(time_ - (e->modifiers() & Qt::ShiftModifier ? 1.0 : 1.0 / fps)); return;
    case Qt::Key_Right:
        if (e->modifiers() & Qt::ControlModifier) { moveClip(1); return; }
        play(false); seek(time_ + (e->modifiers() & Qt::ShiftModifier ? 1.0 : 1.0 / fps)); return;
    case Qt::Key_Home: play(false); seek(0); return;
    case Qt::Key_End: play(false); seek(mode_ == Mode::Film ? project_.filmDuration() : (project_.mediaById(mediaId_) ? project_.mediaById(mediaId_)->duration : 0)); return;
    case Qt::Key_Delete:
    case Qt::Key_Backspace: if (!clipId_.isEmpty()) removeClip(clipId_); return;
    case Qt::Key_C: if (mode_ == Mode::Clip && !mediaId_.isEmpty()) clickCut(time_); return;
    case Qt::Key_S: if (!(e->modifiers() & Qt::ControlModifier)) { splitClip(); return; } break;
    case Qt::Key_Tab: setMode(mode_ == Mode::Clip ? Mode::Film : Mode::Clip); return;
    case Qt::Key_Escape:
        if (trackMode_) {
            trackMode_ = false;
            viewer_->setCursor(Qt::ArrowCursor);
            status_->setText("Motivverfolgung abgebrochen.");
        }
        return;
    default: break;
    }
    QMainWindow::keyPressEvent(e);
}

void MainWindow::closeEvent(QCloseEvent* e)
{
    if (!maybeSave()) {
        e->ignore();
        return;
    }
    play(false);
    importer_->cancel();
    QSettings st;
    st.setValue("win/geometry", saveGeometry());
    st.setValue("win/state", saveState(2));
    e->accept();
}

} // namespace va::app
