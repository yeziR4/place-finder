#pragma once

#include <QJsonObject>
#include <QString>

#include "rep_place_finder_source.h"
#include "logos_module_context.h"

/**
 * The app's backend. The view (qml/Main.qml) talks to it through the contract
 * in place_finder.rep; it talks to the `osm` module, which owns the registry
 * and the map files.
 *
 * Every answer about a region comes from the `osm` module. This class keeps no
 * registry logic of its own.
 */
class PlaceFinderBackend : public PlaceFinderSimpleSource,
                           public LogosModuleContext
{
public:
    /// Load the fixed list of regions the registry covers. Returns an empty
    /// string on success, or the error text.
    QString loadRegions() override;

    /// Ask the registry what it records for one region: the content address
    /// of the map file, its checksum and its version. Returns an empty string
    /// on success, or the error text. A region nobody hosts yet is a normal
    /// answer, not an error.
    QString resolveRegion(QString regionPath) override;

    void onContextReady() override;

private:
    /// One call into the `osm` module. Always returns an object with "ok".
    QJsonObject callSdk(const QString& op, QJsonObject args = QJsonObject());

    /// Open this app's own session with the `osm` module, once.
    QString ensureOpen();

    QString fail(const QString& message);

    bool m_opened = false;
};
