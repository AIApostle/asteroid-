import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ApplicationWindow {
    id: window
    width: 1180
    height: 760
    minimumWidth: 900
    minimumHeight: 620
    visible: true
    title: "Asteroid Developer"
    color: "#101d27"

    property string page: developer.currentProject.project_id ? "Overview" : "Projects"
    property var navigation: [
        {section: "PROJECT", pages: ["Overview"]},
        {section: "CONFIGURE", pages: ["Compute", "Actuators", "Sensors", "Communication", "Intelligence", "Safety"]},
        {section: "DEVELOP", pages: ["Playground", "Simulation"]},
        {section: "SHIP", pages: ["Validate", "Build", "Deploy"]},
        {section: "OPERATE", pages: ["Monitor", "Logs"]},
        {section: "ADVANCED", pages: ["Target", "Diagnostics"]}
    ]

    component ActionButton: Button {
        id: action
        font.pixelSize: 14
        font.weight: Font.DemiBold
        palette.buttonText: "#101d27"
        background: Rectangle {
            radius: 8
            color: action.enabled ? (action.down ? "#9af0d1" : "#76e5bd") : "#42565b"
        }
        contentItem: Text {
            text: action.text
            color: action.enabled ? "#101d27" : "#9aadaa"
            font: action.font
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
        padding: 12
    }

    component NavButton: Button {
        id: nav
        property bool selected: false
        palette.buttonText: "#e9f1ee"
        background: Rectangle { radius: 7; color: nav.selected ? "#294450" : "transparent" }
        contentItem: Text {
            text: nav.text
            color: nav.selected ? "#76e5bd" : "#b4c6c3"
            font.pixelSize: 13
            font.weight: nav.selected ? Font.DemiBold : Font.Normal
            leftPadding: 10
            verticalAlignment: Text.AlignVCenter
        }
        implicitHeight: 34
    }

    Dialog {
        id: createDialog
        title: "Create Robot Project"
        modal: true
        anchors.centerIn: parent
        standardButtons: Dialog.Ok | Dialog.Cancel
        width: 420
        onAccepted: {
            if (developer.createProject(projectField.text, robotField.text)) window.page = "Overview"
        }
        ColumnLayout {
            width: parent.width
            spacing: 10
            Label { text: "PROJECT NAME" }
            TextField { id: projectField; text: "Demo Humanoid"; Layout.fillWidth: true }
            Label { text: "ROBOT NAME" }
            TextField { id: robotField; text: "Demo Humanoid"; Layout.fillWidth: true }
            Label { text: "Robot type: Humanoid  ·  Deployment: Simulation"; wrapMode: Text.WordWrap }
        }
    }

    header: Rectangle {
        height: 66
        color: "#142632"
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 28
            anchors.rightMargin: 28
            Text { text: "▼  ASTEROID DEVELOPER"; color: "#76e5bd"; font.pixelSize: 16; font.weight: Font.Bold }
            Item { Layout.fillWidth: true }
            Text {
                text: developer.runtimeState === "Online" ? "●  TARGET ONLINE" : "○  " + developer.runtimeState.toUpperCase()
                color: developer.runtimeState === "Online" ? "#76e5bd" : "#a4b7b5"
                font.pixelSize: 12
                font.weight: Font.DemiBold
            }
            NavButton { text: "Projects"; onClicked: { developer.closeProject(); if (!developer.currentProject.project_id) window.page = "Projects" } }
        }
    }

    RowLayout {
        anchors.fill: parent
        spacing: 0

        Rectangle {
            width: 210
            Layout.fillHeight: true
            color: "#182a35"
            visible: !!developer.currentProject.project_id
            ScrollView {
                anchors.fill: parent
                anchors.margins: 14
                clip: true
                Column {
                    width: 180
                    spacing: 5
                    Text {
                        text: developer.currentProject.robot_name || "Robot"
                        color: "#e9f1ee"
                        font.pixelSize: 16
                        font.weight: Font.Bold
                        width: parent.width
                        wrapMode: Text.WordWrap
                        bottomPadding: 12
                    }
                    Repeater {
                        model: window.navigation
                        delegate: Column {
                            required property var modelData
                            width: 180
                            spacing: 2
                            Text {
                                text: modelData.section
                                color: "#76e5bd"
                                font.pixelSize: 10
                                font.weight: Font.Bold
                                topPadding: 10
                                bottomPadding: 3
                            }
                            Repeater {
                                model: modelData.pages
                                delegate: NavButton {
                                    required property string modelData
                                    width: 180
                                    text: modelData
                                    selected: window.page === modelData
                                    onClicked: window.page = modelData
                                }
                            }
                        }
                    }
                }
            }
        }

        ScrollView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: availableWidth
            ColumnLayout {
                width: Math.max(620, parent.width - 72)
                x: 36
                y: 34
                spacing: 15

                Text {
                    text: window.page === "Projects" ? "Your Robots" :
                          window.page === "Overview" ? (developer.currentProject.robot_name || "Robot") : window.page
                    color: "#e9f1ee"
                    font.pixelSize: 30
                    font.weight: Font.Bold
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                }
                Text {
                    text: window.page === "Projects" ? "Configure and operate an Asteroid virtual robot." :
                          "Humanoid  /  QNX 8.0  /  Virtual target"
                    color: "#a4b7b5"
                    font.pixelSize: 14
                    Layout.fillWidth: true
                }

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: errorLabel.implicitHeight + 24
                    radius: 8
                    color: "#663e3d"
                    visible: developer.errorText.length > 0
                    Text {
                        id: errorLabel
                        anchors.fill: parent
                        anchors.margins: 12
                        text: developer.errorText
                        color: "#ffded8"
                        wrapMode: Text.WordWrap
                    }
                }

                ColumnLayout {
                    visible: window.page === "Projects"
                    spacing: 16
                    ActionButton { text: "+  Create Robot Project"; onClicked: createDialog.open() }
                    Text { text: "RECENT PROJECTS"; color: "#76e5bd"; font.pixelSize: 11; font.weight: Font.Bold }
                    Repeater {
                        model: developer.projects
                        delegate: Rectangle {
                            required property var modelData
                            Layout.fillWidth: true
                            height: 70
                            radius: 10
                            color: "#213642"
                            RowLayout {
                                anchors.fill: parent
                                anchors.margins: 18
                                Text { text: modelData.name + "  ·  " + modelData.robot_name; color: "#e9f1ee"; font.pixelSize: 16 }
                                Item { Layout.fillWidth: true }
                                ActionButton {
                                    text: "Open"
                                    onClicked: if (developer.openProject(modelData.project_id)) window.page = "Overview"
                                }
                            }
                        }
                    }
                }

                ColumnLayout {
                    visible: window.page === "Overview"
                    spacing: 14
                    Text { text: "Robot profile  ·  " + (developer.profile.robot_id || "Unavailable"); color: "#e9f1ee" }
                    Text { text: "Compute  ·  QNX 8.0 x86_64 in QEMU"; color: "#e9f1ee" }
                    Text { text: "Controlled joints  ·  " + (developer.profile.jointCount || 0); color: "#e9f1ee" }
                    Text { text: "Hardware adapter  ·  " + (developer.profile.adapterId || "Unavailable"); color: "#e9f1ee" }
                    ActionButton { text: "Validate Configuration"; onClicked: { window.page = "Validate"; developer.validateProject() } }
                }

                ColumnLayout {
                    visible: window.page === "Compute"
                    Text { text: "Compute target: QNX virtual target"; color: "#e9f1ee" }
                    Text { text: "Architecture: x86_64  ·  Execution: QEMU"; color: "#a4b7b5" }
                    Text { text: "Physical boards are not supported by this profile."; color: "#a4b7b5" }
                }
                ColumnLayout {
                    visible: window.page === "Actuators"
                    Text { text: "Joints declared by the Asteroid profile"; color: "#a4b7b5" }
                    Repeater {
                        model: developer.profile.controlled_joints || []
                        delegate: Text { required property string modelData; text: modelData; color: "#e9f1ee"; font.pixelSize: 13 }
                    }
                }
                ColumnLayout {
                    visible: window.page === "Sensors"
                    Text { text: "Capabilities declared by the selected profile"; color: "#a4b7b5" }
                    Repeater {
                        model: developer.profile.capabilities || []
                        delegate: Text { required property var modelData; text: modelData.id + "@" + modelData.interface_version; color: "#e9f1ee" }
                    }
                }
                ColumnLayout {
                    visible: window.page === "Communication"
                    Text { text: "Hardware adapter: " + (developer.profile.adapterId || "Unavailable"); color: "#e9f1ee" }
                    Text { text: "Physical buses are not implemented in this reference."; color: "#a4b7b5" }
                }
                ColumnLayout {
                    visible: window.page === "Intelligence"
                    Text { text: "Asteroid Demo Selector"; color: "#e9f1ee"; font.pixelSize: 18 }
                    Text { text: "Deterministic local command mapper. No API key or model download."; color: "#a4b7b5" }
                    Text { text: "Optional Gemini integration remains available through the Asteroid CLI."; color: "#a4b7b5" }
                }
                ColumnLayout {
                    visible: window.page === "Safety"
                    Text { text: "Safety limits are loaded from the selected Asteroid policy."; color: "#e9f1ee" }
                    Text { text: "Policy: " + (developer.currentProject.safety_policy || "Unavailable"); color: "#a4b7b5"; wrapMode: Text.WordWrap; Layout.fillWidth: true }
                }
                ColumnLayout {
                    visible: window.page === "Validate"
                    spacing: 10
                    ActionButton { text: "Validate Configuration"; onClicked: developer.validateProject() }
                    Repeater {
                        model: developer.validation
                        delegate: Text {
                            required property var modelData
                            text: (modelData.ok ? "✓  " : "✕  ") + modelData.label + " — " + modelData.detail
                            color: modelData.ok ? "#76e5bd" : "#ffaaa0"
                            wrapMode: Text.WordWrap
                            width: 700
                        }
                    }
                }
                ColumnLayout {
                    visible: window.page === "Deploy"
                    Text { text: "Virtual robot: " + developer.runtimeState; color: developer.runtimeState === "Online" ? "#76e5bd" : "#e9f1ee"; font.pixelSize: 18 }
                    RowLayout {
                        ActionButton { text: "Start Virtual Robot"; enabled: developer.runtimeState === "Stopped" || developer.runtimeState === "Error"; onClicked: developer.startRuntime() }
                        ActionButton { text: "Stop"; enabled: developer.runtimeState === "Starting" || developer.runtimeState === "Online"; onClicked: developer.stopRuntime() }
                    }
                    Text { text: "Status comes from the actual Asteroid QNX/QEMU session."; color: "#a4b7b5" }
                }
                ColumnLayout {
                    visible: window.page === "Playground"
                    Text { text: "Demo tasks select only actions advertised by the active runtime."; color: "#a4b7b5" }
                    TextField { id: taskField; text: "wave once"; placeholderText: "wave once / open gripper / close gripper"; Layout.preferredWidth: 420 }
                    ActionButton { text: "Run Demo Task"; enabled: developer.runtimeState === "Online"; onClicked: developer.runDemoTask(taskField.text) }
                    RowLayout {
                        ActionButton { text: "Wave"; enabled: developer.runtimeState === "Online"; onClicked: developer.sendAction("wave") }
                        ActionButton { text: "Open Gripper"; enabled: developer.runtimeState === "Online"; onClicked: developer.sendAction("open") }
                        ActionButton { text: "Close Gripper"; enabled: developer.runtimeState === "Online"; onClicked: developer.sendAction("close") }
                    }
                }
                ColumnLayout {
                    visible: window.page === "Monitor" || window.page === "Target"
                    Text { text: "Asteroid runtime: " + developer.runtimeState; color: "#e9f1ee" }
                    ActionButton { text: "Refresh Runtime Status"; enabled: developer.runtimeState === "Online"; onClicked: developer.refreshStatus() }
                }
                Text {
                    visible: window.page === "Build" || window.page === "Simulation" || window.page === "Diagnostics"
                    text: window.page === "Build" ? "The installed package contains a prebuilt QNX virtual reference. Building a new target image requires an authorized QNX SDK and source checkout." :
                          window.page === "Simulation" ? "The separate MuJoCo H1 fixture is not included in this package yet." :
                          "Advanced diagnostics will use Asteroid target probes and service logs."
                    color: "#a4b7b5"
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
                Text { text: "SESSION OUTPUT"; color: "#76e5bd"; font.pixelSize: 11; font.weight: Font.Bold; visible: ["Deploy", "Playground", "Monitor", "Logs", "Target"].indexOf(window.page) >= 0; topPadding: 18 }
                TextArea {
                    visible: ["Deploy", "Playground", "Monitor", "Logs", "Target"].indexOf(window.page) >= 0
                    text: developer.logText || "No session output yet."
                    readOnly: true
                    wrapMode: TextArea.Wrap
                    color: "#d9e8e4"
                    font.family: "monospace"
                    font.pixelSize: 12
                    Layout.fillWidth: true
                    Layout.preferredHeight: 300
                    background: Rectangle { color: "#182a35"; radius: 8 }
                }
                Item { Layout.preferredHeight: 45 }
            }
        }
    }
}
