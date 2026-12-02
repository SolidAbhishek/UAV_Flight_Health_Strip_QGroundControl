/****************************************************************************
 *
 * (c) 2009-2024 QGROUNDCONTROL PROJECT <http://www.qgroundcontrol.org>
 *
 * QGroundControl is licensed according to the terms in the file
 * COPYING.md in the root of the source code directory.
 *
 ****************************************************************************/

#pragma once

#include <QtCore/QElapsedTimer>
#include <QtCore/QHash>
#include <QtCore/QList>
#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QTimer>
#include <QtCore/QStringList>

class Vehicle;

/// Flight Health Strip backend.
///
/// Watches the active Vehicle's Facts (battery percentRemaining, GPS count/lock) and its
/// VehicleLinkManager (communicationLost, heartbeat age, MAVLink loss %) and reduces each
/// metric to one of Ok / Warning / Critical. Whenever a metric gets *worse* a single alert is
/// raised for the QML banner. Duplicate alerts are suppressed: an alert fires only on an upward
/// severity transition, never while a metric sits at the same level, and the same
/// (metric, level) pair cannot re-alert within a cooldown window even if the value flaps.
/// Hysteresis on the battery/GPS thresholds prevents flapping in the first place.
class FlightHealthMonitor : public QObject
{
    Q_OBJECT

    Q_PROPERTY(bool     vehicleAvailable    READ vehicleAvailable   NOTIFY vehicleAvailableChanged)

    Q_PROPERTY(int      batteryState        READ batteryState       NOTIFY batteryChanged)
    Q_PROPERTY(double   batteryPercent      READ batteryPercent     NOTIFY batteryChanged)      // NaN when unknown
    Q_PROPERTY(QString  batteryText         READ batteryText        NOTIFY batteryChanged)

    Q_PROPERTY(int      gpsState            READ gpsState           NOTIFY gpsChanged)
    Q_PROPERTY(int      gpsSatellites       READ gpsSatellites      NOTIFY gpsChanged)
    Q_PROPERTY(int      gpsFixType          READ gpsFixType         NOTIFY gpsChanged)
    Q_PROPERTY(QString  gpsText             READ gpsText            NOTIFY gpsChanged)

    Q_PROPERTY(int      linkState           READ linkState          NOTIFY linkChanged)
    Q_PROPERTY(QString  linkText            READ linkText           NOTIFY linkChanged)

    Q_PROPERTY(int      overallState        READ overallState       NOTIFY overallStateChanged)

    Q_PROPERTY(bool     alertActive         READ alertActive        NOTIFY alertChanged)
    Q_PROPERTY(int      alertLevel          READ alertLevel         NOTIFY alertChanged)
    Q_PROPERTY(QString  alertText           READ alertText          NOTIFY alertChanged)
    Q_PROPERTY(int      alertCount          READ alertCount         NOTIFY alertChanged)       // total alerts raised (debug/test aid)
    Q_PROPERTY(QStringList alertHistory     READ alertHistory       NOTIFY alertChanged)

    // Thresholds (exposed so they can be tuned from QML / custom builds)
    Q_PROPERTY(double   batteryWarnPercent  MEMBER _batteryWarnPercent  NOTIFY thresholdsChanged)
    Q_PROPERTY(double   batteryCritPercent  MEMBER _batteryCritPercent  NOTIFY thresholdsChanged)
    Q_PROPERTY(int      gpsWarnSatellites   MEMBER _gpsWarnSats         NOTIFY thresholdsChanged)
    Q_PROPERTY(int      gpsCritSatellites   MEMBER _gpsCritSats         NOTIFY thresholdsChanged)
    Q_PROPERTY(int      alertTimeoutMs      MEMBER _alertTimeoutMs      NOTIFY thresholdsChanged)

public:
    enum HealthState {
        Unknown  = 0,
        Ok       = 1,
        Warning  = 2,
        Critical = 3,
    };
    Q_ENUM(HealthState)

    explicit FlightHealthMonitor(QObject *parent = nullptr);
    ~FlightHealthMonitor() override;

    static void registerQmlTypes();

    bool    vehicleAvailable() const { return !_vehicle.isNull(); }
    int     batteryState()  const { return _batteryState; }
    double  batteryPercent() const { return _batteryPercent; }
    QString batteryText()   const;
    int     gpsState()      const { return _gpsState; }
    int     gpsSatellites() const { return _gpsSats; }
    int     gpsFixType()    const { return _gpsFixType; }
    QString gpsText()       const;
    int     linkState()     const { return _linkState; }
    QString linkText()      const { return _linkText; }
    int     overallState()  const;
    bool    alertActive()   const { return _alertActive; }
    int     alertLevel()    const { return _alertLevel; }
    QString alertText()     const { return _alertText; }
    int     alertCount()    const { return _alertCount; }
    QStringList alertHistory() const { return _alertHistory; }

    /// Hide the banner. The underlying condition is still latched, so the same alert will not re-appear.
    Q_INVOKABLE void dismissAlert();

    /// Pure classification helpers (static so they are trivially unit-testable).
    static HealthState classifyBattery(double percent, HealthState previous, double warn, double crit, double hysteresis);
    static HealthState classifyGps(int satellites, int fixType, HealthState previous, int warnSats, int critSats);
    static QString stateName(int state);

signals:
    void vehicleAvailableChanged();
    void batteryChanged();
    void gpsChanged();
    void linkChanged();
    void overallStateChanged();
    void alertChanged();
    void thresholdsChanged();
    /// Fired exactly once per degradation event.
    void healthDegraded(const QString &metric, int level, const QString &message);

private slots:
    void _activeVehicleChanged(Vehicle *vehicle);
    void _evaluateBattery();
    void _evaluateGps();
    void _scheduleGpsEvaluation();
    void _evaluateLink();
    void _batteriesChanged();
    void _alertTimeout();

private:
    void _connectVehicle(Vehicle *vehicle);
    void _disconnectVehicle();
    void _updateMetric(const QString &metric, int &stateRef, int newState, const QString &message);
    void _raiseAlert(const QString &metric, int level, const QString &message);

    QPointer<Vehicle>   _vehicle;
    QList<QMetaObject::Connection> _vehicleConnections;
    QList<QMetaObject::Connection> _batteryConnections;

    int     _batteryState   = Unknown;
    double  _batteryPercent = qQNaN();

    int     _gpsState       = Unknown;
    int     _gpsSats        = 0;
    int     _gpsFixType     = 0;
    bool    _gpsSeen        = false;    ///< GPS stays Unknown until the first GPS_RAW_INT arrives

    int     _linkState      = Unknown;
    QString _linkText;
    QElapsedTimer _lastMessageTimer;
    QTimer  _linkTimer;
    QTimer  _gpsCoalesceTimer;          ///< count + lock arrive as separate fact updates; classify once both are in

    struct LinkSample { qint64 tMs; quint64 received; quint64 lost; };
    QList<LinkSample> _linkSamples;     ///< ~1 Hz samples of the MAVLink counters for a sliding-window loss rate
    double  _windowLossPct  = 0.0;
    void    _sampleLinkCounters();

    int     _lastOverall    = Unknown;

    bool    _alertActive    = false;
    int     _alertLevel     = Unknown;
    QString _alertText;
    QString _alertMetric;
    int     _alertCount     = 0;
    QStringList _alertHistory;
    QTimer  _alertTimer;
    QHash<QString, qint64> _lastAlertMs;    ///< key "metric/level" -> monotonic ms of last alert
    QElapsedTimer _clock;

    double  _batteryWarnPercent = 30.0;
    double  _batteryCritPercent = 15.0;
    double  _batteryHysteresis  = 2.0;
    int     _gpsWarnSats        = 6;
    int     _gpsCritSats        = 4;
    int     _linkWarnMs         = 1500;     ///< no MAVLink traffic for this long -> Warning
    double  _linkWarnLossPct    = 10.0;     ///< MAVLink loss over the window above this -> Warning
    int     _linkLossWindowMs   = 5000;     ///< sliding window for the loss rate (QGC's own figure is cumulative)
    int     _alertTimeoutMs     = 8000;     ///< Warning banners auto-hide; Critical banners stay until dismissed/recovered
    int     _alertCooldownMs    = 15000;    ///< same metric+level cannot re-alert within this window

    static constexpr int kMaxHistory = 20;
};
