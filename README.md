# UAV Flight Health Strip for QGroundControl

A **Flight Health Strip** for the QGroundControl **Fly View**. It shows **battery %, GPS satellites/fix and telemetry link status**, each colour-coded **OK / Warning / Critical**. When health gets worse, an **alert banner** appears once, with no repeats.

Built on QGroundControl `Stable_V5.0` (Qt 6.8.3) on Ubuntu 24.04. Tested against ArduCopter 4.7.3 SITL.

![Flight Health Strip states](docs/health_strip_states.png)

## Design

```mermaid
flowchart LR
    V["Vehicle (QGC)<br/>battery / GPS facts,<br/>VehicleLinkManager"] -->|signals| M["FlightHealthMonitor (C++)<br/>classify + alert logic"]
    M -->|Q_PROPERTYs| Q["FlightHealthStrip.qml<br/>tiles + banner"]
```

**C++ backend, QML front end.** `FlightHealthMonitor` is a `QObject` registered with `qmlRegisterType` as `QGroundControl.Controllers/FlightHealthMonitor`. It holds all the logic. The QML only binds to its properties (`batteryState`, `gpsText`, `alertText`, …) and draws them.

**Uses QGC's Vehicle/Fact system.** It follows the active vehicle (`MultiVehicleManager::activeVehicleChanged`) and reacts to Fact signals. It doesn't parse MAVLink itself.

| Metric | Source | OK | Warning | Critical |
|---|---|---|---|---|
| Battery | `VehicleBatteryFactGroup::percentRemaining` (lowest battery wins) | > 30 % | ≤ 30 % | ≤ 15 % |
| GPS | GPS fact group: `count`, `lock` | 3D fix, ≥ 6 sats | 2D fix or 4–5 sats | no fix or < 4 sats |
| Link | `VehicleLinkManager::communicationLost`, last-message age, loss counters | healthy | no data > 1.5 s or loss > 10 % (5 s window) | comms lost |

The strip's border shows the worst of the three states.

**No duplicate alerts:**
1. An alert fires **only when a state gets worse** (OK→Warning→Critical). Battery dropping 25 → 24 → 23 % raises one alert, not three.
2. **Hysteresis** stops flicker near a threshold. Battery must rise 2 % above a threshold to recover, and GPS needs one more satellite than the limit.
3. A **15 s cooldown per (metric, level)** blocks repeats if a value keeps bouncing across a threshold.
4. A Warning never covers a Critical banner. Warning banners hide after 8 s. Critical banners stay until the user dismisses them or the metric recovers.

**Problems found while testing:**
* QGC's `mavlinkLossPercent` is effectively cumulative, so after one outage the link would look degraded for the rest of the session. The monitor computes loss over a **5 s sliding window** instead.
* GPS stays *Unknown* until the first `GPS_RAW_INT` arrives, so connecting doesn't raise a false "GPS lost" alert.
* The GPS `count` and `lock` facts update separately. They're merged into one evaluation so the alert message is right.

## Repository contents

This repo holds **only the files added or changed** on top of QGroundControl `Stable_V5.0`:

| File | Change |
|---|---|
| `src/FlightDisplay/FlightHealthMonitor.h/.cc` | **New:** C++ backend |
| `src/FlightDisplay/FlightHealthStrip.qml` | **New:** strip and banner UI |
| `src/FlightDisplay/FlyViewWidgetLayer.qml` | Places the strip top-centre in the Fly View |
| `src/FlightDisplay/CMakeLists.txt`, `src/QGCApplication.cc` | Build and QML type registration |
| `src/MAVLink/LibEvents/CMakeLists.txt` | Build fix: pins libevents, whose `main` no longer builds with QGC 5.0's MAVLink headers |
| `tools/flight_health_sitl/` | SITL launcher, link-fault relay, fault-injection script, mock vehicle |

## Build

```bash
git clone --recursive -b Stable_V5.0 https://github.com/mavlink/qgroundcontrol.git
git clone https://github.com/SolidAbhishek/UAV_Flight_Health_Strip_QGroundControl.git health
cp -r health/src health/tools qgroundcontrol/          # overlay the changes

# Qt 6.8.3 (plus system packages from qgroundcontrol/tools/setup/install-dependencies-debian.sh)
pip install aqtinstall && aqt install-qt linux desktop 6.8.3 linux_gcc_64 -O ~/Qt -m qtcharts \
    qtlocation qtpositioning qtspeech qt5compat qtmultimedia qtserialport qtimageformats \
    qtshadertools qtconnectivity qtquick3d qtsensors

cd qgroundcontrol
~/Qt/6.8.3/gcc_64/bin/qt-cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DQGC_ENABLE_GST_VIDEOSTREAMING=OFF
cmake --build build -j6
```

## Testing in SITL

```
ArduCopter SITL --TCP 5760--> link_relay.py --UDP 14550--> QGroundControl
      ^--TCP 5762-- health_scenario.py (battery / GPS faults; link faults via relay)
```

```bash
cd tools/flight_health_sitl          # pip install pymavlink
./run_sitl.sh                        # 1: ArduCopter SITL
python3 link_relay.py                # 2: relay with link-fault injection
../../build/Release/QGroundControl   # 3: connects automatically on UDP 14550
python3 health_scenario.py demo      # 4: scripted run of every fault below
```

| Fault | Command | How it's made |
|---|---|---|
| Low battery | `battery 25` / `battery 10` | `MAV_CMD_BATTERY_RESET` sets the remaining % |
| GPS loss | `gps sats 5` / `gps off` | SITL params `SIM_GPS1_NUMSATS`, `SIM_GPS1_ENABLE` |
| Link loss | `link loss 40` / `link down` | The relay drops a share of, or all, MAVLink frames |
| Restore | `reset` | |

`mock_vehicle.py` is a small pymavlink vehicle for working on the UI without SITL.

## Limitations
* Only the active vehicle is monitored.
* No unit tests yet. The classification functions (`classifyBattery`, `classifyGps`) are static and pure, so they're ready for QGC's `UnitTest` framework.
