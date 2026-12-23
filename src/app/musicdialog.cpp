#include "musicdialog.h"
#include <QComboBox>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QNetworkReply>
#include <QPushButton>
#include <QSettings>
#include <QTabWidget>
#include <QTableWidget>
#include <QUrl>
#include <QUrlQuery>
#include <QVBoxLayout>
#include "audioplayer.h"
#include "media/decoder.h"

namespace va::app {

MusicDialog::MusicDialog(const QString& cacheDir, QWidget* parent)
    : QDialog(parent), cacheDir_(cacheDir)
{
    setWindowTitle("Musik wählen");
    setMinimumSize(760, 520);
    player_ = new AudioPlayer(this);
    auto* lay = new QVBoxLayout(this);
    tabs_ = new QTabWidget;
    lay->addWidget(tabs_, 1);

    // --- Suche
    auto* searchPage = new QWidget;
    auto* sl = new QVBoxLayout(searchPage);
    auto* row = new QHBoxLayout;
    source_ = new QComboBox;
    source_->addItem("Openverse (CC-Lizenzen, ohne Anmeldung)", "openverse");
    source_->addItem("Jamendo (Creative Commons, mit Client-ID)", "jamendo");
    row->addWidget(source_);
    query_ = new QLineEdit;
    query_->setPlaceholderText("Suchbegriff, z. B. upbeat, cinematic, piano …");
    row->addWidget(query_, 1);
    searchBtn_ = new QPushButton("Suchen");
    searchBtn_->setDefault(true);
    row->addWidget(searchBtn_);
    sl->addLayout(row);
    auto* jrow = new QHBoxLayout;
    jrow->addWidget(new QLabel("Jamendo Client-ID:"));
    jamendoId_ = new QLineEdit(QSettings().value("music/jamendoClientId").toString());
    jamendoId_->setPlaceholderText("kostenlos unter developer.jamendo.com");
    jrow->addWidget(jamendoId_, 1);
    sl->addLayout(jrow);
    table_ = new QTableWidget(0, 5);
    table_->setHorizontalHeaderLabels({ "Titel", "Künstler", "Dauer", "Lizenz", "Quelle" });
    table_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SingleSelection);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    sl->addWidget(table_, 1);
    auto* brow = new QHBoxLayout;
    previewBtn_ = new QPushButton("Vorhören");
    takeBtn_ = new QPushButton("Übernehmen");
    auto* openBtn = new QPushButton("Seite öffnen");
    brow->addWidget(previewBtn_);
    brow->addWidget(openBtn);
    brow->addStretch(1);
    brow->addWidget(takeBtn_);
    sl->addLayout(brow);
    tabs_->addTab(searchPage, "Freie Musik suchen");

    // --- Eigener Ordner
    auto* filePage = new QWidget;
    auto* fl = new QVBoxLayout(filePage);
    fileLabel_ = new QLabel("Eigene Musikdatei (z. B. aus Pixabay heruntergeladen – dort gilt die Pixabay-Lizenz).");
    fileLabel_->setWordWrap(true);
    fl->addWidget(fileLabel_);
    auto* fileBtn = new QPushButton("Datei wählen …");
    fl->addWidget(fileBtn);
    fl->addStretch(1);
    tabs_->addTab(filePage, "Eigener Ordner");

    status_ = new QLabel;
    status_->setWordWrap(true);
    lay->addWidget(status_);
    auto* close = new QPushButton("Schließen");
    auto* crow = new QHBoxLayout;
    crow->addStretch(1);
    crow->addWidget(close);
    lay->addLayout(crow);

    connect(searchBtn_, &QPushButton::clicked, this, &MusicDialog::search);
    connect(query_, &QLineEdit::returnPressed, this, &MusicDialog::search);
    connect(previewBtn_, &QPushButton::clicked, this, &MusicDialog::preview);
    connect(takeBtn_, &QPushButton::clicked, this, &MusicDialog::takeHit);
    connect(openBtn, &QPushButton::clicked, this, [this] {
        int r = table_->currentRow();
        if (r >= 0 && r < hits_.size() && !hits_[r].pageUrl.isEmpty()) QDesktopServices::openUrl(QUrl(hits_[r].pageUrl));
    });
    connect(fileBtn, &QPushButton::clicked, this, &MusicDialog::chooseFile);
    connect(close, &QPushButton::clicked, this, &QDialog::reject);
    connect(jamendoId_, &QLineEdit::editingFinished, this, [this] { QSettings().setValue("music/jamendoClientId", jamendoId_->text().trimmed()); });
}

MusicDialog::~MusicDialog()
{
    player_->stop();
}

QString MusicDialog::jamendoClientId() const
{
    return jamendoId_->text().trimmed();
}

void MusicDialog::search()
{
    QString q = query_->text().trimmed();
    if (q.isEmpty()) return;
    hits_.clear();
    showHits();
    QUrl url;
    QString src = source_->currentData().toString();
    if (src == "openverse") {
        url = QUrl("https://api.openverse.org/v1/audio/");
        QUrlQuery qq;
        qq.addQueryItem("q", q);
        qq.addQueryItem("page_size", "30");
        qq.addQueryItem("category", "music");
        url.setQuery(qq);
    } else {
        if (jamendoClientId().isEmpty()) {
            status_->setText("Für Jamendo wird eine Client-ID gebraucht (kostenlos unter developer.jamendo.com).");
            return;
        }
        url = QUrl("https://api.jamendo.com/v3.0/tracks/");
        QUrlQuery qq;
        qq.addQueryItem("client_id", jamendoClientId());
        qq.addQueryItem("format", "json");
        qq.addQueryItem("limit", "30");
        qq.addQueryItem("search", q);
        qq.addQueryItem("audioformat", "mp32");
        qq.addQueryItem("include", "licenses");
        url.setQuery(qq);
    }
    status_->setText("Suche läuft …");
    searchBtn_->setEnabled(false);
    QNetworkRequest req(url);
    req.setHeader(QNetworkRequest::UserAgentHeader, "VideoApp/1.0 (Knauff)");
    QNetworkReply* rep = net_.get(req);
    connect(rep, &QNetworkReply::finished, this, [this, rep, src] {
        rep->deleteLater();
        searchBtn_->setEnabled(true);
        if (rep->error() != QNetworkReply::NoError) {
            status_->setText("Suche fehlgeschlagen: " + rep->errorString());
            return;
        }
        QJsonDocument doc = QJsonDocument::fromJson(rep->readAll());
        QJsonArray arr = src == "openverse" ? doc.object()["results"].toArray() : doc.object()["results"].toArray();
        for (const QJsonValue& v : arr) {
            const QJsonObject o = v.toObject();
            MusicHit h;
            h.source = src;
            if (src == "openverse") {
                h.id = o["id"].toString();
                h.title = o["title"].toString();
                h.artist = o["creator"].toString();
                h.license = o["license"].toString().toUpper() + (o["license_version"].toString().isEmpty() ? "" : " " + o["license_version"].toString());
                h.licenseUrl = o["license_url"].toString();
                h.pageUrl = o["foreign_landing_url"].toString();
                h.fileUrl = o["url"].toString();
                h.attribution = o["attribution"].toString();
                h.duration = o["duration"].toDouble() / 1000.0;
            } else {
                h.id = o["id"].toString();
                h.title = o["name"].toString();
                h.artist = o["artist_name"].toString();
                h.license = "CC (Jamendo)";
                h.licenseUrl = o["license_ccurl"].toString();
                h.pageUrl = o["shareurl"].toString();
                h.fileUrl = o["audio"].toString();
                h.attribution = h.title + " – " + h.artist + " (Jamendo, " + h.licenseUrl + ")";
                h.duration = o["duration"].toDouble();
            }
            if (!h.fileUrl.isEmpty()) hits_.push_back(h);
        }
        status_->setText(QString("%1 Treffer").arg(hits_.size()));
        showHits();
    });
}

void MusicDialog::showHits()
{
    table_->setRowCount(hits_.size());
    for (int i = 0; i < hits_.size(); ++i) {
        const MusicHit& h = hits_[i];
        table_->setItem(i, 0, new QTableWidgetItem(h.title));
        table_->setItem(i, 1, new QTableWidgetItem(h.artist));
        table_->setItem(i, 2, new QTableWidgetItem(h.duration > 0 ? QString("%1:%2").arg(int(h.duration) / 60).arg(int(h.duration) % 60, 2, 10, QChar('0')) : "–"));
        table_->setItem(i, 3, new QTableWidgetItem(h.license));
        table_->setItem(i, 4, new QTableWidgetItem(h.source == "openverse" ? "Openverse" : "Jamendo"));
    }
}

void MusicDialog::download(const MusicHit& hit, std::function<void(const QString&)> done)
{
    QDir().mkpath(cacheDir_ + "/musik");
    QString ext = QFileInfo(QUrl(hit.fileUrl).path()).suffix().toLower();
    if (ext.isEmpty() || ext.size() > 4) ext = "mp3";
    QString name = QString::fromLatin1(QCryptographicHash::hash((hit.source + hit.id + hit.fileUrl).toUtf8(), QCryptographicHash::Sha1).toHex().left(16));
    QString local = cacheDir_ + "/musik/" + name + "." + ext;
    if (QFileInfo::exists(local)) {
        done(local);
        return;
    }
    status_->setText("Wird geladen: " + hit.title + " …");
    QNetworkRequest req{ QUrl(hit.fileUrl) };
    req.setHeader(QNetworkRequest::UserAgentHeader, "VideoApp/1.0 (Knauff)");
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    QNetworkReply* rep = net_.get(req);
    connect(rep, &QNetworkReply::downloadProgress, this, [this, hit](qint64 r, qint64 t) {
        if (t > 0) status_->setText(QString("Wird geladen: %1 … %2 %").arg(hit.title).arg(int(100.0 * r / t)));
    });
    connect(rep, &QNetworkReply::finished, this, [this, rep, local, done] {
        rep->deleteLater();
        if (rep->error() != QNetworkReply::NoError) {
            status_->setText("Laden fehlgeschlagen: " + rep->errorString());
            return;
        }
        QFile f(local);
        if (!f.open(QIODevice::WriteOnly)) {
            status_->setText("Konnte nicht speichern: " + local);
            return;
        }
        f.write(rep->readAll());
        f.close();
        status_->setText("Geladen.");
        done(local);
    });
}

void MusicDialog::preview()
{
    int r = table_->currentRow();
    if (r < 0 || r >= hits_.size()) return;
    if (player_->playing()) {
        player_->stop();
        previewBtn_->setText("Vorhören");
        return;
    }
    download(hits_[r], [this](const QString& local) {
        player_->setProvider([local](double start, double len, std::vector<float>& out) {
            media::AudioBuffer buf;
            if (!media::decodeAudio(local.toStdString(), -1, 48000, 2, buf, start, len)) return false;
            out = std::move(buf.samples);
            return !out.empty();
        });
        player_->start(0);
        previewBtn_->setText("Stopp");
    });
}

void MusicDialog::takeHit()
{
    int r = table_->currentRow();
    if (r < 0 || r >= hits_.size()) return;
    MusicHit h = hits_[r];
    download(h, [this, h](const QString& local) {
        player_->stop();
        result_.path = local;
        result_.title = h.title;
        result_.artist = h.artist;
        result_.license = h.license;
        result_.licenseUrl = h.licenseUrl;
        result_.sourceUrl = h.pageUrl;
        result_.attribution = h.attribution;
        accept();
    });
}

void MusicDialog::chooseFile()
{
    QSettings st;
    QString f = QFileDialog::getOpenFileName(this, "Musikdatei", st.value("music/dir").toString(), "Musik (*.mp3 *.m4a *.wav *.flac *.ogg *.aac);;Alle Dateien (*)");
    if (f.isEmpty()) return;
    st.setValue("music/dir", QFileInfo(f).absolutePath());
    player_->stop();
    result_.path = f;
    result_.title = QFileInfo(f).completeBaseName();
    result_.license = "eigene Datei";
    accept();
}

} // namespace va::app
