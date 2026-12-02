/****************************************************************************
 *
 * (c) 2009-2024 QGROUNDCONTROL PROJECT <http://www.qgroundcontrol.org>
 *
 * QGroundControl is licensed according to the terms in the file
 * COPYING.md in the root of the source code directory.
 *
 ****************************************************************************/

#include "FlightHealthMonitor.h"

#include "Fact.h"
#include "FactGroup.h"
#include "MultiVehicleManager.h"
#include "QGCLoggingCategory.h"
#include "QmlObjectListModel.h"
#include "Vehicle.h"
#include "VehicleBatteryFactGroup.h"
#include "VehicleLinkManager.h"

#include <QtCore/QDateTime>
#include <QtCore/QtMath>
#include <QtQml/QQmlEngine>

QGC_LOGGING_CATEGORY(FlightHealthMonitorLog, "qgc.flightdisplay.flighthealthmonitor")

namespace {
    // MAVLink GPS_FIX_TYPE values we care about
    // (0 = NO_GPS, 1 = NO_FIX)
    constexpr int kFix2D   = 2;
    constexpr int kFix3D   = 3;
}

FlightHealthMonitor::FlightHealthMonitor(QObject *parent)
    : QObject(parent)
{
    _clock.start();

    _linkTimer.setInterval(250);
    (void) connect(&_linkTimer, &QTimer::timeout, this, &FlightHealthMonitor::_evaluateLink);
    _linkTimer.start();

    _gpsCoalesceTimer.setSingleShot(true);
    _gpsCoalesceTimer.setInterval(0);
    (void) connect(&_gpsCoalesceTimer, &QTimer::timeout, this, &FlightHealthMonitor::_evaluateGps);

    _alertTimer.setSingleShot(true);
    (void) connect(&_alertTimer, &QTimer::timeout, this, &FlightHealthMonitor::_alertTimeout);

    (void) connect(this, &FlightHealthMonitor::thresholdsChanged, this, [this]() {
        _evaluateBattery();
        _evaluateGps();
    });

    MultiVehicleManager *const mvm = MultiVehicleManager::instance();
    (void) connect(mvm, &MultiVehicleManager::activeVehicleChanged, this, &FlightHealthMonitor::_activeVehicleChanged);
    _activeVehicleChanged(mvm->activeVehicle());
}

FlightHealthMonitor::~FlightHealthMonitor()
{
    _disconnectVehicle();
}

void FlightHealthMonitor::registerQmlTypes()
{
    (void) qmlRegisterType<FlightHealthMonitor>("QGroundControl.Controllers", 1, 0, "FlightHealthMonitor");
}

/*===========================================================================*/
// Classification (pure functions)

FlightHealthMonitor::HealthState FlightHealthMonitor::classifyBattery(double percent, HealthState previous, double warn, double crit, double hysteresis)
{
    if (qIsNaN(percent) || (percent < 0.0)) {
        return Unknown;
    }

    HealthState state = Ok;
    if (percent <= crit) {
        state = Critical;
    } else if (percent <= warn) {
        state = Warning;
    }

    // Hysteresis: only allow an *improvement* once we are clearly past the threshold.
    // This stops the strip (and the alert banner) from flapping when the value hovers at a limit.
    if (state < previous) {
        if ((previous == Critical) && (percent <= (crit + hysteresis))) {
            state = Critical;
        } else if ((previous >= Warning) && (state == Ok) && (percent <= (warn + hysteresis))) {
            state = Warning;
        }
    }
    return state;
}

FlightHealthMonitor::HealthState FlightHealthMonitor::classifyGps(int satellites, int fixType, HealthState previous, int warnSats, int critSats)
{
    HealthState state = Ok;
    if ((fixType < kFix2D) || (satellites < critSats)) {
        state = Critical;
    } else if ((fixType < kFix3D) || (satellites < warnSats)) {
        state = Warning;
    }

    // Satellite count jitters by +/-1 all the time; require one extra satellite to step back up.
    if ((state < previous) && (previous != Unknown) && (fixType >= kFix2D)) {
        if ((previous == Critical) && (satellites < (critSats + 1))) {
            state = Critical;
        } else if ((state == Ok) && (satellites < (warnSats + 1))) {
            state = Warning;
        }
    }
    return state;
}

QString FlightHealthMonitor::stateName(int state)
{
    switch (state) {
    case Ok:        return QStringLiteral("OK");
    case Warning:   return QStringLiteral("Warning");
    case Critical:  return QStringLiteral("Critical");
    default:        return QStringLiteral("Unknown");
    }
}

/*===========================================================================*/
// Vehicle hookup

void FlightHealthMonitor::_activeVehicleChanged(Vehicle *vehicle)
{
    if (vehicle == _vehicle) {
        return;
    }

    _disconnectVehicle();
    _connectVehicle(vehicle);
    emit vehicleAvailableChanged();

    _evaluateBattery();
    _evaluateGps();
    _evaluateLink();
}

void FlightHealthMonitor::_connectVehicle(Vehicle *vehicle)
{
    _vehicle = vehicle;
    if (!vehicle) {
        return;
    }

    qCDebug(FlightHealthMonitorLog) << "Monitoring vehicle" << vehicle->id();
    _lastMessageTimer.start();

    // Any MAVLink traffic from the vehicle refreshes the link age
    _vehicleConnections << connect(vehicle, &Vehicle::mavlinkMessageReceived, this, [this](const mavlink_message_t &message) {
        _lastMessageTimer.restart();
        if (!_gpsSeen && (message.msgid == MAVLINK_MSG_ID_GPS_RAW_INT)) {
            _gpsSeen = true;
            // Let the GPS fact group process this message first, then classify
            _scheduleGpsEvaluation();
        }
    });
    _vehicleConnections << connect(vehicle->vehicleLinkManager(), &VehicleLinkManager::communicationLostChanged, this, &FlightHealthMonitor::_evaluateLink);

    // GPS facts
    FactGroup *const gps = vehicle->gpsFactGroup();
    if (Fact *const count = gps->getFact(QStringLiteral("count"))) {
        _vehicleConnections << connect(count, &Fact::rawValueChanged, this, &FlightHealthMonitor::_scheduleGpsEvaluation);
    }
    if (Fact *const lock = gps->getFact(QStringLiteral("lock"))) {
        _vehicleConnections << connect(lock, &Fact::rawValueChanged, this, &FlightHealthMonitor::_scheduleGpsEvaluation);
    }

    // Battery fact groups are created dynamically as BATTERY_STATUS messages arrive
    QmlObjectListModel *const batteries = vehicle->batteries();
    _vehicleConnections << connect(batteries, &QmlObjectListModel::countChanged, this, &FlightHealthMonitor::_batteriesChanged);
    _batteriesChanged();
}

void FlightHealthMonitor::_disconnectVehicle()
{
    for (const QMetaObject::Connection &c : std::as_const(_vehicleConnections)) {
        (void) disconnect(c);
    }
    for (const QMetaObject::Connection &c : std::as_const(_batteryConnections)) {
        (void) disconnect(c);
    }
    _vehicleConnections.clear();
    _batteryConnections.clear();
    _vehicle.clear();
    _gpsSeen = false;
    _linkSamples.clear();
    _windowLossPct = 0.0;

    // A new vehicle starts with a clean slate: no latched alerts carried over
    _lastAlertMs.clear();
}

void FlightHealthMonitor::_batteriesChanged()
{
    for (const QMetaObject::Connection &c : std::as_const(_batteryConnections)) {
        (void) disconnect(c);
    }
    _batteryConnections.clear();

    if (!_vehicle) {
        return;
    }

    QmlObjectListModel *const batteries = _vehicle->batteries();
    for (int i = 0; i < batteries->count(); i++) {
        VehicleBatteryFactGroup *const group = batteries->value<VehicleBatteryFactGroup*>(i);
        if (group) {
            _batteryConnections << connect(group->percentRemaining(), &Fact::rawValueChanged, this, &FlightHealthMonitor::_evaluateBattery);
        }
    }
    _evaluateBattery();
}

/*===========================================================================*/
// Evaluation

void FlightHealthMonitor::_evaluateBattery()
{
    double lowest = qQNaN();
    if (_vehicle) {
        QmlObjectListModel *const batteries = _vehicle->batteries();
        for (int i = 0; i < batteries->count(); i++) {
            VehicleBatteryFactGroup *const group = batteries->value<VehicleBatteryFactGroup*>(i);
            if (!group) {
                continue;
            }
            const double pct = group->percentRemaining()->rawValue().toDouble();
            if (qIsNaN(pct) || (pct < 0.0)) {
                continue;
            }
            if (qIsNaN(lowest) || (pct < lowest)) {
                lowest = pct;  // worst battery governs vehicle health
            }
        }
    }

    const bool valueChanged = !((qIsNaN(lowest) && qIsNaN(_batteryPercent)) || qFuzzyCompare(lowest + 1.0, _batteryPercent + 1.0));
    _batteryPercent = lowest;

    const HealthState newState = classifyBattery(lowest, static_cast<HealthState>(_batteryState),
                                                 _batteryWarnPercent, _batteryCritPercent, _batteryHysteresis);
    const QString msg = (newState == Critical)
        ? tr("Battery CRITICAL: %1% remaining - land now").arg(qRound(lowest))
        : tr("Battery low: %1% remaining").arg(qRound(lowest));

    const int before = _batteryState;
    _updateMetric(QStringLiteral("battery"), _batteryState, newState, msg);
    if (valueChanged || (before != _batteryState)) {
        emit batteryChanged();
    }
}

void FlightHealthMonitor::_scheduleGpsEvaluation()
{
    _gpsCoalesceTimer.start();
}

void FlightHealthMonitor::_evaluateGps()
{
    int sats = 0;
    int fix  = 0;
    HealthState newState = Unknown;

    if (_vehicle && _gpsSeen) {
        FactGroup *const gps = _vehicle->gpsFactGroup();
        const Fact *const count = gps->getFact(QStringLiteral("count"));
        const Fact *const lock  = gps->getFact(QStringLiteral("lock"));
        sats = count ? count->rawValue().toInt() : 0;
        fix  = lock  ? lock->rawValue().toInt()  : 0;
        newState = classifyGps(sats, fix, static_cast<HealthState>(_gpsState), _gpsWarnSats, _gpsCritSats);
    }

    const bool valueChanged = (sats != _gpsSats) || (fix != _gpsFixType);
    _gpsSats    = sats;
    _gpsFixType = fix;

    QString msg;
    if (fix < kFix2D) {
        msg = tr("GPS lost: no fix (%1 satellites)").arg(sats);
    } else if (newState == Critical) {
        msg = tr("GPS CRITICAL: only %1 satellites").arg(sats);
    } else if (fix < kFix3D) {
        msg = tr("GPS degraded: 2D fix only (%1 satellites)").arg(sats);
    } else {
        msg = tr("GPS weak: %1 satellites").arg(sats);
    }

    const int before = _gpsState;
    _updateMetric(QStringLiteral("gps"), _gpsState, newState, msg);
    if (valueChanged || (before != _gpsState)) {
        emit gpsChanged();
    }
}

void FlightHealthMonitor::_sampleLinkCounters()
{
    // Vehicle::mavlinkLossPercent() is (cumulative + previous) / 2, so after a single outage it stays
    // elevated for the rest of the session. Use a sliding window over the raw counters instead.
    const qint64 now = _clock.elapsed();
    if (!_linkSamples.isEmpty() && ((now - _linkSamples.last().tMs) < 1000)) {
        return;
    }
    _linkSamples.append({ now, _vehicle->mavlinkReceivedCount(), _vehicle->mavlinkLossCount() });
    while ((_linkSamples.size() > 2) && ((now - _linkSamples.first().tMs) > _linkLossWindowMs)) {
        _linkSamples.removeFirst();
    }

    const LinkSample &first = _linkSamples.first();
    const LinkSample &last  = _linkSamples.last();
    const quint64 received  = last.received - first.received;
    const quint64 lost      = (last.lost >= first.lost) ? (last.lost - first.lost) : 0;
    _windowLossPct = ((received + lost) > 0) ? (100.0 * lost / (received + lost)) : 0.0;
}

void FlightHealthMonitor::_evaluateLink()
{
    HealthState newState = Unknown;
    QString text = QStringLiteral("--");
    QString msg;

    if (_vehicle) {
        const qint64 ageMs   = _lastMessageTimer.isValid() ? _lastMessageTimer.elapsed() : 0;
        _sampleLinkCounters();
        const double lossPct = _windowLossPct;

        if (_vehicle->vehicleLinkManager()->communicationLost()) {
            newState = Critical;
            text = tr("Lost");
            msg  = tr("Telemetry link LOST (no data for %1 s)").arg(ageMs / 1000.0, 0, 'f', 1);
        } else if (ageMs > _linkWarnMs) {
            newState = Warning;
            text = tr("Stale %1s").arg(ageMs / 1000.0, 0, 'f', 1);
            msg  = tr("Telemetry link degraded: no data for %1 s").arg(ageMs / 1000.0, 0, 'f', 1);
        } else if (lossPct > _linkWarnLossPct) {
            newState = Warning;
            text = tr("Loss %1%").arg(qRound(lossPct));
            msg  = tr("Telemetry link degraded: %1% packet loss").arg(qRound(lossPct));
        } else {
            newState = Ok;
            text = tr("OK");
        }
    }

    const int before = _linkState;
    _updateMetric(QStringLiteral("link"), _linkState, newState, msg);
    if ((text != _linkText) || (before != _linkState)) {
        _linkText = text;
        emit linkChanged();
    }
}

int FlightHealthMonitor::overallState() const
{
    return qMax(_batteryState, qMax(_gpsState, _linkState));
}

QString FlightHealthMonitor::batteryText() const
{
    return qIsNaN(_batteryPercent) ? QStringLiteral("--") : QStringLiteral("%1%").arg(qRound(_batteryPercent));
}

QString FlightHealthMonitor::gpsText() const
{
    if (!_vehicle || !_gpsSeen) {
        return QStringLiteral("--");
    }
    QString fix;
    switch (_gpsFixType) {
    case 0:  fix = tr("No GPS"); break;
    case 1:  fix = tr("No fix"); break;
    case 2:  fix = tr("2D");     break;
    case 3:  fix = tr("3D");     break;
    case 4:  fix = tr("DGPS");   break;
    case 5:  fix = tr("RTK flt"); break;
    case 6:  fix = tr("RTK fix"); break;
    default: fix = tr("3D+");    break;
    }
    return QStringLiteral("%1 (%2)").arg(_gpsSats).arg(fix);
}

/*===========================================================================*/
// Alerting

void FlightHealthMonitor::_updateMetric(const QString &metric, int &stateRef, int newState, const QString &message)
{
    const int oldState = stateRef;
    if (newState == oldState) {
        return;     // same level -> never re-alert (duplicate suppression #1)
    }
    stateRef = newState;

    qCDebug(FlightHealthMonitorLog) << metric << stateName(oldState) << "->" << stateName(newState);

    if ((newState > oldState) && (newState >= Warning)) {
        _raiseAlert(metric, newState, message);
    } else if ((newState < oldState) && _alertActive && (_alertMetric == metric) && (newState < _alertLevel)) {
        // The condition that raised the visible banner has recovered: clear it
        dismissAlert();
    }

    if (overallState() != _lastOverall) {
        _lastOverall = overallState();
        emit overallStateChanged();
    }
}

void FlightHealthMonitor::_raiseAlert(const QString &metric, int level, const QString &message)
{
    // Duplicate suppression #2: the same metric+level cannot alert again within the cooldown window,
    // even if the value bounced across a threshold faster than the hysteresis could absorb.
    const QString key = QStringLiteral("%1/%2").arg(metric).arg(level);
    const qint64 now = _clock.elapsed();
    const auto it = _lastAlertMs.constFind(key);
    if ((it != _lastAlertMs.constEnd()) && ((now - it.value()) < _alertCooldownMs)) {
        qCDebug(FlightHealthMonitorLog) << "Suppressed duplicate alert" << key;
        return;
    }
    _lastAlertMs.insert(key, now);

    _alertCount++;
    _alertHistory.prepend(QStringLiteral("%1  [%2] %3")
                          .arg(QDateTime::currentDateTime().toString(QStringLiteral("hh:mm:ss")), stateName(level), message));
    while (_alertHistory.size() > kMaxHistory) {
        _alertHistory.removeLast();
    }

    emit healthDegraded(metric, level, message);

    // Never let a lower-severity alert hide a Critical banner that is still showing
    if (!_alertActive || (level >= _alertLevel)) {
        _alertActive = true;
        _alertLevel  = level;
        _alertText   = message;
        _alertMetric = metric;
        if (level >= Critical) {
            _alertTimer.stop();     // critical stays up until dismissed or recovered
        } else {
            _alertTimer.start(_alertTimeoutMs);
        }
    }
    emit alertChanged();
}

void FlightHealthMonitor::dismissAlert()
{
    if (!_alertActive) {
        return;
    }
    _alertTimer.stop();
    _alertActive = false;
    _alertMetric.clear();
    emit alertChanged();
}

void FlightHealthMonitor::_alertTimeout()
{
    dismissAlert();
}
