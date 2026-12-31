#include "place_finder_backend.h"

// Generated from metadata.json "dependencies": gives modules().osm.
#include "logos_sdk.h"

#include <QByteArray>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMetaObject>
#include <QTimer>

#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>

namespace {

// The registry this app reads, as published in the logos-osm README
// (deployment of 2026-12-23 on Logos testnet v0.4).
const char kSequencerUrl[] = "https://testnet.lez.logos.co";
const char kProgramAccountHex[] =
    "e5f426063b8c8092fecb95f6459cbe728df5879574245bcca252cb1ce5842ca0";

// The `osm` module keeps one configuration per session id. Using our own id
// keeps this app from changing the settings of any other app that uses it.
const char kSession[] = "place_finder";

// The text the `osm` module answers with when a region is in the fixed set
// but nobody has hosted it. It has no structured signal for this yet.
const char kNotRegistered[] = "is not registered on chain";

const int kPollMs = 1000;
const int kMaxResults = 50;

QString asQString(const QString& s) { return s; }
QString asQString(const std::string& s) { return QString::fromStdString(s); }

// Where this app keeps the `osm` session's state and cache. Basecamp sets
// LOGOS_USER_DIR for its modules; outside it, fall back to the home folder.
QString dataDir()
{
    QString base = qEnvironmentVariable("LOGOS_USER_DIR");
    if (base.isEmpty()) {
        base = QDir::homePath() + QStringLiteral("/.logos");
    }
    return QDir(base).filePath(QStringLiteral("place-finder"));
}

QString compact(const QJsonObject& o)
{
    return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

QString megabytes(double bytes)
{
    return QString::number(bytes / (1024.0 * 1024.0), 'f', 1) + QStringLiteral(" MB");
}

// Map files are zlib-compressed in blocks. Qt's qUncompress is zlib with a
// four-byte big-endian size in front, so put that size in front and call it.
bool inflateBlock(const uint8_t* in, size_t inLen, size_t rawSize, std::vector<uint8_t>& out)
{
    QByteArray framed;
    framed.resize(static_cast<qsizetype>(inLen + 4));
    char* p = framed.data();
    p[0] = static_cast<char>((rawSize >> 24) & 0xff);
    p[1] = static_cast<char>((rawSize >> 16) & 0xff);
    p[2] = static_cast<char>((rawSize >> 8) & 0xff);
    p[3] = static_cast<char>(rawSize & 0xff);
    std::memcpy(p + 4, in, inLen);

    const QByteArray raw = qUncompress(framed);
    if (static_cast<size_t>(raw.size()) != rawSize) {
        return false;
    }
    out.assign(raw.constBegin(), raw.constEnd());
    return true;
}

} // namespace

PlaceFinderBackend::~PlaceFinderBackend()
{
    m_cancelScan.store(true);
    if (m_scanThread.joinable()) {
        m_scanThread.join();
    }
}

void PlaceFinderBackend::onContextReady()
{
    loadRegions();
}

QJsonObject PlaceFinderBackend::callSdk(const QString& op, QJsonObject args)
{
    args.insert(QStringLiteral("session"), QString::fromLatin1(kSession));
    const QString reply = asQString(modules().osm.invokeOpJson(op, compact(args)));

    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(reply.toUtf8(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        QJsonObject bad;
        bad.insert(QStringLiteral("ok"), false);
        bad.insert(QStringLiteral("error"),
                   QStringLiteral("the osm module gave an answer that is not JSON (%1)")
                       .arg(op));
        return bad;
    }
    return doc.object();
}

QString PlaceFinderBackend::fail(const QString& message)
{
    setLastError(message);
    return message;
}

QString PlaceFinderBackend::ensureOpen()
{
    if (m_opened) {
        return QString();
    }
    const QDir dir(dataDir());
    QJsonObject args;
    args.insert(QStringLiteral("state_path"), dir.filePath(QStringLiteral("osm-state.json")));
    args.insert(QStringLiteral("cache_dir"), dir.filePath(QStringLiteral("osm-cache")));
    args.insert(QStringLiteral("sequencer_url"), QString::fromLatin1(kSequencerUrl));
    args.insert(QStringLiteral("program_account_hex"), QString::fromLatin1(kProgramAccountHex));

    const QJsonObject reply = callSdk(QStringLiteral("open"), args);
    if (!reply.value(QStringLiteral("ok")).toBool()) {
        return reply.value(QStringLiteral("error")).toString(QStringLiteral("could not open the osm module"));
    }
    m_opened = true;
    return QString();
}

QString PlaceFinderBackend::loadRegions()
{
    const QString openError = ensureOpen();
    if (!openError.isEmpty()) {
        setSdkReady(false);
        return fail(openError);
    }
    const QJsonObject reply = callSdk(QStringLiteral("regions"));
    if (!reply.value(QStringLiteral("ok")).toBool()) {
        setSdkReady(false);
        return fail(reply.value(QStringLiteral("error")).toString(QStringLiteral("could not list regions")));
    }
    const QJsonArray regions = reply.value(QStringLiteral("result")).toObject()
                                   .value(QStringLiteral("regions")).toArray();
    setRegionsJson(QString::fromUtf8(QJsonDocument(regions).toJson(QJsonDocument::Compact)));
    setSdkReady(true);
    setLastError(QString());
    return QString();
}

QString PlaceFinderBackend::lookup(const QString& regionPath, QJsonObject& entry, bool& registered)
{
    registered = false;
    const QString openError = ensureOpen();
    if (!openError.isEmpty()) {
        return openError;
    }
    QJsonObject args;
    args.insert(QStringLiteral("region"), regionPath);
    const QJsonObject reply = callSdk(QStringLiteral("lookup"), args);
    if (!reply.value(QStringLiteral("ok")).toBool()) {
        const QString error = reply.value(QStringLiteral("error")).toString();
        if (error.contains(QLatin1String(kNotRegistered))) {
            return QString();
        }
        return error.isEmpty() ? QStringLiteral("lookup failed") : error;
    }
    entry = reply.value(QStringLiteral("result")).toObject();
    registered = true;
    return QString();
}

QString PlaceFinderBackend::resolveRegion(QString regionPath)
{
    QJsonObject entry;
    bool registered = false;
    const QString error = lookup(regionPath, entry, registered);
    if (!error.isEmpty()) {
        setResolvedJson(QString());
        return fail(error);
    }

    QJsonObject answer;
    answer.insert(QStringLiteral("region"), regionPath);
    answer.insert(QStringLiteral("registered"), registered);
    if (registered) {
        answer.insert(QStringLiteral("level"), entry.value(QStringLiteral("level")));
        answer.insert(QStringLiteral("parent"), entry.value(QStringLiteral("parent")));
        answer.insert(QStringLiteral("mirrors"), entry.value(QStringLiteral("mirrors")));
        answer.insert(QStringLiteral("registrars"), entry.value(QStringLiteral("registrars")));
        answer.insert(QStringLiteral("latest"), entry.value(QStringLiteral("latest")));
    }
    setResolvedJson(compact(answer));
    setLastError(QString());
    return QString();
}

QString PlaceFinderBackend::cachedMapPath(const QString& regionPath, const QString& checksumHex)
{
    const QJsonObject reply = callSdk(QStringLiteral("catalog"));
    if (!reply.value(QStringLiteral("ok")).toBool()) {
        return QString();
    }
    const QJsonArray records = reply.value(QStringLiteral("result")).toArray();
    for (const QJsonValue& value : records) {
        const QJsonObject record = value.toObject();
        if (record.value(QStringLiteral("region")).toString() != regionPath) {
            continue;
        }
        if (record.value(QStringLiteral("md5")).toString().compare(checksumHex, Qt::CaseInsensitive) != 0) {
            continue;
        }
        const QString path = record.value(QStringLiteral("path")).toString();
        if (!path.isEmpty() && QFileInfo::exists(path)) {
            return path;
        }
    }
    return QString();
}

void PlaceFinderBackend::backToIdle(const QString& error)
{
    if (m_pollTimer) {
        m_pollTimer->stop();
    }
    m_fetchJobId.clear();
    m_fetchRegion.clear();
    setProgressText(QString());
    // A map that was already loaded stays loaded and searchable.
    setStage(loadedRegion().isEmpty() ? QStringLiteral("idle") : QStringLiteral("ready"));
    setLastError(error);
}

QString PlaceFinderBackend::openMap(QString regionPath)
{
    if (stage() == QLatin1String("fetching") || stage() == QLatin1String("scanning")) {
        return fail(QStringLiteral("already getting a map; cancel it first"));
    }

    QJsonObject entry;
    bool registered = false;
    const QString error = lookup(regionPath, entry, registered);
    if (!error.isEmpty()) {
        return fail(error);
    }
    const QJsonObject latest = entry.value(QStringLiteral("latest")).toObject();
    const QString cid = latest.value(QStringLiteral("cid")).toString();
    const QString checksum = latest.value(QStringLiteral("checksum")).toString();
    if (!registered || cid.isEmpty() || checksum.isEmpty()) {
        return fail(QStringLiteral("nobody hosts %1 on Logos yet, so there is no verified map to search")
                        .arg(regionPath));
    }

    setLastError(QString());

    // Already on this machine with the checksum the registry records.
    const QString cached = cachedMapPath(regionPath, checksum);
    if (!cached.isEmpty()) {
        startScan(regionPath, cached);
        return QString();
    }

    // A map file can take minutes to download, so the module runs it as a
    // job: it answers with a job id at once and we ask how the job is doing.
    QJsonObject args;
    args.insert(QStringLiteral("region"), regionPath);
    args.insert(QStringLiteral("cid"), cid);
    args.insert(QStringLiteral("md5_hex"), checksum);
    args.insert(QStringLiteral("job"), true);
    const QJsonObject reply = callSdk(QStringLiteral("fetch"), args);
    if (!reply.value(QStringLiteral("ok")).toBool()) {
        return fail(reply.value(QStringLiteral("error")).toString(QStringLiteral("could not start the download")));
    }
    m_fetchJobId = reply.value(QStringLiteral("result")).toObject()
                       .value(QStringLiteral("job_id")).toString();
    if (m_fetchJobId.isEmpty()) {
        return fail(QStringLiteral("the osm module started a download but gave no job id"));
    }
    m_fetchRegion = regionPath;
    setStage(QStringLiteral("fetching"));
    setProgressText(QStringLiteral("Getting the map for %1...").arg(regionPath));

    if (!m_pollTimer) {
        m_pollTimer = new QTimer(this);
        m_pollTimer->setInterval(kPollMs);
        QObject::connect(m_pollTimer, &QTimer::timeout, this, [this]() { pollFetch(); });
    }
    m_pollTimer->start();
    return QString();
}

void PlaceFinderBackend::pollFetch()
{
    if (m_fetchJobId.isEmpty()) {
        if (m_pollTimer) m_pollTimer->stop();
        return;
    }
    QJsonObject args;
    args.insert(QStringLiteral("job_id"), m_fetchJobId);
    const QJsonObject reply = callSdk(QStringLiteral("job_status"), args);
    if (!reply.value(QStringLiteral("ok")).toBool()) {
        backToIdle(reply.value(QStringLiteral("error")).toString(QStringLiteral("lost track of the download")));
        return;
    }
    const QJsonObject job = reply.value(QStringLiteral("result")).toObject();
    const QString state = job.value(QStringLiteral("state")).toString();

    if (state == QLatin1String("running") || state == QLatin1String("cancelling")) {
        const QJsonObject progress = job.value(QStringLiteral("progress")).toObject();
        const double done = progress.value(QStringLiteral("done")).toDouble();
        const double total = progress.value(QStringLiteral("total")).toDouble();
        QString text = state == QLatin1String("cancelling")
                           ? QStringLiteral("Stopping the download...")
                           : progress.value(QStringLiteral("phase_label")).toString(QStringLiteral("Getting the map"));
        if (done > 0 && total > 0) {
            text += QStringLiteral(": %1 of %2").arg(megabytes(done), megabytes(total));
        } else if (done > 0) {
            text += QStringLiteral(": %1").arg(megabytes(done));
        }
        setProgressText(text);
        return;
    }

    const QString region = m_fetchRegion;
    if (state == QLatin1String("done")) {
        const QString path = job.value(QStringLiteral("result")).toObject()
                                 .value(QStringLiteral("path")).toString();
        m_pollTimer->stop();
        m_fetchJobId.clear();
        m_fetchRegion.clear();
        if (path.isEmpty()) {
            backToIdle(QStringLiteral("the download finished but the osm module gave no file path"));
            return;
        }
        startScan(region, path);
        return;
    }
    if (state == QLatin1String("cancelled")) {
        backToIdle(QString());
        return;
    }
    backToIdle(job.value(QStringLiteral("error")).toString(QStringLiteral("the download failed")));
}

void PlaceFinderBackend::startScan(const QString& regionPath, const QString& mapPath)
{
    // Any earlier scan has finished by now (stage is not "scanning").
    if (m_scanThread.joinable()) {
        m_scanThread.join();
    }
    m_cancelScan.store(false);
    setStage(QStringLiteral("scanning"));
    setProgressText(QStringLiteral("Reading the map for %1...").arg(regionPath));

    const std::string pathUtf8 = mapPath.toStdString();
    m_scanThread = std::thread([this, regionPath, pathUtf8]() {
        std::vector<pf::Place> places;
        pf::ScanResult result;

        std::error_code ec;
        const std::filesystem::path path = std::filesystem::u8path(pathUtf8);
        const auto sizeOnDisk = std::filesystem::file_size(path, ec);
        const double fileBytes = ec ? 0.0 : static_cast<double>(sizeOnDisk);
        std::ifstream in(path, std::ios::binary);
        if (!in) {
            result.error = "could not open the map file";
        } else {
            uint64_t lastReported = 0;
            result = pf::scan_places(in, inflateBlock, places,
                                     [this, &lastReported, fileBytes](const pf::ScanStats& stats) {
                if (m_cancelScan.load()) {
                    return false;
                }
                // Report about every 8 MB read.
                if (stats.bytes - lastReported >= 8ull * 1024 * 1024) {
                    lastReported = stats.bytes;
                    QString text = QStringLiteral("Reading the map: %1").arg(megabytes(static_cast<double>(stats.bytes)));
                    if (fileBytes > 0) {
                        text += QStringLiteral(" of %1").arg(megabytes(fileBytes));
                    }
                    text += QStringLiteral(", %1 places so far").arg(stats.places);
                    QMetaObject::invokeMethod(this, [this, text]() {
                        if (stage() == QLatin1String("scanning")) setProgressText(text);
                    }, Qt::QueuedConnection);
                }
                return true;
            });
        }

        QMetaObject::invokeMethod(this, [this, regionPath, result, moved = std::move(places)]() mutable {
            finishScan(regionPath, std::move(moved), result);
        }, Qt::QueuedConnection);
    });
}

void PlaceFinderBackend::finishScan(const QString& regionPath, std::vector<pf::Place> places,
                                    const pf::ScanResult& result)
{
    if (result.cancelled) {
        backToIdle(QString());
        return;
    }
    if (!result.ok) {
        backToIdle(QStringLiteral("could not read the map for %1: %2")
                       .arg(regionPath, QString::fromStdString(result.error)));
        return;
    }
    m_places = std::move(places);
    setLoadedRegion(regionPath);
    setPlacesCount(static_cast<int>(m_places.size()));
    setProgressText(QString());
    setLastError(QString());
    setStage(QStringLiteral("ready"));
}

QString PlaceFinderBackend::cancel()
{
    if (stage() == QLatin1String("fetching") && !m_fetchJobId.isEmpty()) {
        QJsonObject args;
        args.insert(QStringLiteral("job_id"), m_fetchJobId);
        const QJsonObject reply = callSdk(QStringLiteral("cancel_job"), args);
        if (!reply.value(QStringLiteral("ok")).toBool()) {
            return fail(reply.value(QStringLiteral("error")).toString(QStringLiteral("could not cancel")));
        }
        setProgressText(QStringLiteral("Stopping the download..."));
        return QString();
    }
    if (stage() == QLatin1String("scanning")) {
        m_cancelScan.store(true);
        setProgressText(QStringLiteral("Stopping..."));
    }
    return QString();
}

QString PlaceFinderBackend::searchPlaces(QString query)
{
    QJsonArray out;
    if (stage() == QLatin1String("ready")) {
        const std::vector<const pf::Place*> hits =
            pf::search(m_places, query.toStdString(), static_cast<size_t>(kMaxResults));
        for (const pf::Place* place : hits) {
            QJsonObject o;
            o.insert(QStringLiteral("name"), QString::fromStdString(place->name));
            o.insert(QStringLiteral("name_en"), QString::fromStdString(place->name_en));
            o.insert(QStringLiteral("kind"), QString::fromStdString(place->kind));
            o.insert(QStringLiteral("lat"), place->lat);
            o.insert(QStringLiteral("lon"), place->lon);
            out.append(o);
        }
    }
    return QString::fromUtf8(QJsonDocument(out).toJson(QJsonDocument::Compact));
}
