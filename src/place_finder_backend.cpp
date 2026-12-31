#include "place_finder_backend.h"

// Generated from metadata.json "dependencies": gives modules().osm.
#include "logos_sdk.h"

#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>

#include <string>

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

} // namespace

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

QString PlaceFinderBackend::resolveRegion(QString regionPath)
{
    const QString openError = ensureOpen();
    if (!openError.isEmpty()) {
        return fail(openError);
    }

    QJsonObject args;
    args.insert(QStringLiteral("region"), regionPath);
    const QJsonObject reply = callSdk(QStringLiteral("lookup"), args);

    QJsonObject answer;
    answer.insert(QStringLiteral("region"), regionPath);

    if (!reply.value(QStringLiteral("ok")).toBool()) {
        const QString error = reply.value(QStringLiteral("error")).toString();
        if (!error.contains(QLatin1String(kNotRegistered))) {
            setResolvedJson(QString());
            return fail(error.isEmpty() ? QStringLiteral("lookup failed") : error);
        }
        answer.insert(QStringLiteral("registered"), false);
        setResolvedJson(compact(answer));
        setLastError(QString());
        return QString();
    }

    const QJsonObject entry = reply.value(QStringLiteral("result")).toObject();
    answer.insert(QStringLiteral("registered"), true);
    answer.insert(QStringLiteral("level"), entry.value(QStringLiteral("level")));
    answer.insert(QStringLiteral("parent"), entry.value(QStringLiteral("parent")));
    answer.insert(QStringLiteral("mirrors"), entry.value(QStringLiteral("mirrors")));
    answer.insert(QStringLiteral("registrars"), entry.value(QStringLiteral("registrars")));
    answer.insert(QStringLiteral("latest"), entry.value(QStringLiteral("latest")));
    setResolvedJson(compact(answer));
    setLastError(QString());
    return QString();
}
