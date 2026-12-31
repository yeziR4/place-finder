#pragma once

#include <QJsonObject>
#include <QString>

#include <atomic>
#include <thread>
#include <vector>

#include "rep_place_finder_source.h"
#include "logos_module_context.h"
#include "pbf_places.h"

class QTimer;

/**
 * The app's backend. The view (qml/Main.qml) talks to it through the contract
 * in place_finder.rep; it talks to the `osm` module, which owns the registry
 * and the map files.
 *
 * Every answer about a region, and every map file, comes from the `osm`
 * module. What this class adds is reading the places out of a map file
 * (core/pbf_places) and searching them.
 */
class PlaceFinderBackend : public PlaceFinderSimpleSource,
                           public LogosModuleContext
{
public:
    ~PlaceFinderBackend() override;

    /// Load the fixed list of regions the registry covers. Returns an empty
    /// string on success, or the error text.
    QString loadRegions() override;

    /// Ask the registry what it records for one region: the content address
    /// of the map file, its checksum and its version. Returns an empty string
    /// on success, or the error text. A region nobody hosts yet is a normal
    /// answer, not an error.
    QString resolveRegion(QString regionPath) override;

    /// Get the region's map file through the `osm` module (which checks it
    /// against the on-chain checksum), then read the places out of it. Returns
    /// at once; `stage` and `progressText` report how it is going.
    QString openMap(QString regionPath) override;

    /// Stop a download or a scan that is running.
    QString cancel() override;

    /// Search the loaded map's places by name. Returns a JSON array, best
    /// match first, of {name, name_en, kind, lat, lon}.
    QString searchPlaces(QString query) override;

    void onContextReady() override;

private:
    /// One call into the `osm` module. Always returns an object with "ok".
    QJsonObject callSdk(const QString& op, QJsonObject args = QJsonObject());

    /// Open this app's own session with the `osm` module, once.
    QString ensureOpen();

    /// Read one region's registry entry. `registered` is false, with no
    /// error, when the region is in the set but nobody hosts it.
    QString lookup(const QString& regionPath, QJsonObject& entry, bool& registered);

    /// The path of a map file already on this machine whose checksum is the
    /// one the registry records, or an empty string.
    QString cachedMapPath(const QString& regionPath, const QString& checksumHex);

    void pollFetch();
    void startScan(const QString& regionPath, const QString& mapPath);
    void finishScan(const QString& regionPath, std::vector<pf::Place> places,
                    const pf::ScanResult& result);
    void backToIdle(const QString& error);

    QString fail(const QString& message);

    bool m_opened = false;

    QTimer* m_pollTimer = nullptr;
    QString m_fetchJobId;
    QString m_fetchRegion;

    std::thread m_scanThread;
    std::atomic<bool> m_cancelScan{false};
    std::vector<pf::Place> m_places;
};
