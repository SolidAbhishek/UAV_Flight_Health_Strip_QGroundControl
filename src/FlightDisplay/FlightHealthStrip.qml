/****************************************************************************
 *
 * (c) 2009-2024 QGROUNDCONTROL PROJECT <http://www.qgroundcontrol.org>
 *
 * QGroundControl is licensed according to the terms in the file
 * COPYING.md in the root of the source code directory.
 *
 ****************************************************************************/

import QtQuick
import QtQuick.Layouts

import QGroundControl
import QGroundControl.Controls
import QGroundControl.Controllers
import QGroundControl.Palette
import QGroundControl.ScreenTools

/// Flight Health Strip: Battery / GPS / Link tiles colour-coded OK / Warning / Critical,
/// plus an alert banner that appears (once) whenever a metric gets worse.
/// All logic lives in the C++ FlightHealthMonitor; this file is presentation only.
Column {
    id:         _root
    spacing:    ScreenTools.defaultFontPixelHeight * 0.4

    property alias monitor: healthMonitor

    readonly property real _tileMinWidth:   ScreenTools.defaultFontPixelWidth * 13
    readonly property real _pad:            ScreenTools.defaultFontPixelWidth * 0.75

    // Mirror of FlightHealthMonitor::HealthState (C++ enum values are the source of truth)
    readonly property int stateUnknown:     0
    readonly property int stateOk:          1
    readonly property int stateWarning:     2
    readonly property int stateCritical:    3

    QGCPalette { id: qgcPal; colorGroupEnabled: true }

    FlightHealthMonitor { id: healthMonitor }

    function stateColor(level) {
        switch (level) {
        case stateOk:        return qgcPal.colorGreen
        case stateWarning:   return qgcPal.colorOrange
        case stateCritical:  return qgcPal.colorRed
        default:                            return qgcPal.colorGrey
        }
    }

    function stateLabel(level) {
        switch (level) {
        case stateOk:        return qsTr("OK")
        case stateWarning:   return qsTr("WARN")
        case stateCritical:  return qsTr("CRIT")
        default:                            return qsTr("N/A")
        }
    }

    // ---------------------------------------------------------------- Strip
    Rectangle {
        id:                         strip
        anchors.horizontalCenter:   parent.horizontalCenter
        width:                      stripRow.width + _pad * 2
        height:                     stripRow.height + _pad * 2
        radius:                     ScreenTools.defaultFontPixelWidth / 2
        color:                      Qt.rgba(qgcPal.window.r, qgcPal.window.g, qgcPal.window.b, 0.85)
        border.width:               2
        border.color:               stateColor(healthMonitor.overallState)

        Row {
            id:                 stripRow
            anchors.centerIn:   parent
            spacing:            _pad

            HealthTile {
                title:      qsTr("Battery")
                icon:       "/qmlimages/Battery.svg"
                value:      healthMonitor.batteryText
                health:     healthMonitor.batteryState
            }
            HealthTile {
                title:      qsTr("GPS")
                icon:       "/qmlimages/Gps.svg"
                value:      healthMonitor.gpsText
                health:     healthMonitor.gpsState
            }
            HealthTile {
                title:      qsTr("Link")
                icon:       "/qmlimages/TelemRSSI.svg"
                value:      healthMonitor.linkText
                health:     healthMonitor.linkState
            }
        }
    }

    // ---------------------------------------------------------------- Alert banner
    Rectangle {
        id:                         banner
        anchors.horizontalCenter:   parent.horizontalCenter
        width:                      Math.max(strip.width, bannerRow.implicitWidth + _pad * 3)
        height:                     bannerRow.implicitHeight + _pad * 2
        radius:                     ScreenTools.defaultFontPixelWidth / 2
        color:                      stateColor(healthMonitor.alertLevel)
        visible:                    opacity > 0
        opacity:                    healthMonitor.alertActive ? 1 : 0

        Behavior on opacity { NumberAnimation { duration: 200 } }

        // Draw the eye on a fresh Critical alert
        SequentialAnimation on scale {
            id:         pulse
            running:    false
            NumberAnimation { to: 1.06; duration: 120 }
            NumberAnimation { to: 1.0;  duration: 120 }
        }
        Connections {
            target: healthMonitor
            function onHealthDegraded(metric, level, message) { pulse.restart() }
        }

        RowLayout {
            id:                 bannerRow
            anchors.fill:       parent
            anchors.margins:    _pad
            spacing:            _pad

            QGCLabel {
                text:               healthMonitor.alertLevel === stateCritical ? "⛔" : "⚠"
                color:              "white"
                font.pointSize:     ScreenTools.largeFontPointSize
            }
            QGCLabel {
                Layout.fillWidth:   true
                text:               healthMonitor.alertText
                color:              "white"
                font.bold:          true
                font.pointSize:     ScreenTools.mediumFontPointSize
            }
            QGCLabel {
                text:               "✕"
                color:              "white"
                font.pointSize:     ScreenTools.mediumFontPointSize
                MouseArea {
                    anchors.fill:       parent
                    anchors.margins:    -ScreenTools.defaultFontPixelWidth
                    onClicked:          healthMonitor.dismissAlert()
                }
            }
        }
    }

    // ---------------------------------------------------------------- Tile
    component HealthTile: Rectangle {
        property string title
        property string icon
        property string value
        property int    health: 0

        width:          Math.max(_tileMinWidth, tileRow.implicitWidth + _pad * 2)
        height:         tileRow.implicitHeight + _pad
        radius:         ScreenTools.defaultFontPixelWidth / 3
        color:          Qt.rgba(stateColor(health).r, stateColor(health).g, stateColor(health).b, 0.25)
        border.width:   1
        border.color:   stateColor(health)

        Behavior on color { ColorAnimation { duration: 250 } }

        RowLayout {
            id:                 tileRow
            anchors.centerIn:   parent
            spacing:            _pad

            QGCColoredImage {
                Layout.preferredWidth:  ScreenTools.defaultFontPixelHeight * 1.4
                Layout.preferredHeight: Layout.preferredWidth
                source:                 icon
                fillMode:               Image.PreserveAspectFit
                sourceSize.height:      height
                color:                  stateColor(health)
            }
            Column {
                QGCLabel {
                    text:           title + "  • " + stateLabel(health)
                    font.pointSize: ScreenTools.smallFontPointSize
                    color:          stateColor(health)
                    font.bold:      true
                }
                QGCLabel {
                    text:           value
                    font.pointSize: ScreenTools.mediumFontPointSize
                    font.bold:      true
                }
            }
        }
    }
}
