import QtQuick 2.15
import QtQuick.Window 2.15
import ThuthiBrowser 1.0

Window {
    id: root
    width: 1200
    height: 800
    visible: true
    title: "thuthi-browser"
    color: "#1b1b19"

    // Tab strip
    Rectangle {
        id: tabBar
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: 34
        color: "#161615"

        Row {
            anchors.left: parent.left
            anchors.leftMargin: 4
            anchors.verticalCenter: parent.verticalCenter
            spacing: 4

            Repeater {
                model: BrowserTabs.tabs

                Rectangle {
                    width: 180
                    height: 28
                    radius: 6
                    color: modelData.active ? "#2e2e2c" : (tabMouse.containsMouse ? "#232321" : "transparent")

                    Text {
                        anchors.left: parent.left
                        anchors.leftMargin: 10
                        anchors.right: closeButton.left
                        anchors.rightMargin: 4
                        anchors.verticalCenter: parent.verticalCenter
                        text: modelData.title !== "" ? modelData.title : modelData.url
                        color: modelData.active ? "#ecece9" : "#a0a09a"
                        font.pixelSize: 12
                        elide: Text.ElideRight
                    }

                    Rectangle {
                        id: closeButton
                        z: 1
                        anchors.right: parent.right
                        anchors.rightMargin: 6
                        anchors.verticalCenter: parent.verticalCenter
                        width: 16
                        height: 16
                        radius: 4
                        color: closeMouse.containsMouse ? "#4a4a46" : "transparent"

                        Text {
                            anchors.centerIn: parent
                            text: "×"
                            color: "#c3c3be"
                            font.pixelSize: 13
                        }

                        MouseArea {
                            id: closeMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            onClicked: BrowserTabs.closeTab(modelData.index)
                        }
                    }

                    MouseArea {
                        id: tabMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        onClicked: BrowserTabs.setActiveIndex(modelData.index)
                    }
                }
            }

            Rectangle {
                width: 28
                height: 28
                radius: 6
                color: newTabMouse.containsMouse ? "#3d3d39" : "transparent"

                Text {
                    anchors.centerIn: parent
                    text: "+"
                    color: "#ecece9"
                    font.pixelSize: 18
                }

                MouseArea {
                    id: newTabMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    onClicked: BrowserTabs.createTab("about:blank")
                }
            }
        }
    }

    // Toolbar
    Rectangle {
        id: toolbar
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: tabBar.bottom
        height: 44
        color: "#242422"

        Rectangle {
            id: backButton
            anchors.left: parent.left
            anchors.leftMargin: 8
            anchors.verticalCenter: parent.verticalCenter
            width: 32
            height: 28
            radius: 6
            color: backArea.containsMouse ? "#3d3d39" : "transparent"

            Text {
                anchors.centerIn: parent
                text: "‹"
                color: "#ecece9"
                font.pixelSize: 22
            }

            MouseArea {
                id: backArea
                anchors.fill: parent
                hoverEnabled: true
                onClicked: BrowserTabs.goBack()
            }
        }

        Rectangle {
            id: forwardButton
            anchors.left: backButton.right
            anchors.leftMargin: 4
            anchors.verticalCenter: parent.verticalCenter
            width: 32
            height: 28
            radius: 6
            color: forwardArea.containsMouse ? "#3d3d39" : "transparent"

            Text {
                anchors.centerIn: parent
                text: "›"
                color: "#ecece9"
                font.pixelSize: 22
            }

            MouseArea {
                id: forwardArea
                anchors.fill: parent
                hoverEnabled: true
                onClicked: BrowserTabs.goForward()
            }
        }

        Rectangle {
            id: goButton
            anchors.right: parent.right
            anchors.rightMargin: 8
            anchors.verticalCenter: parent.verticalCenter
            width: 44
            height: 28
            radius: 6
            color: goArea.containsMouse ? "#3d3d39" : "#323230"

            Text {
                anchors.centerIn: parent
                text: "이동"
                color: "#ecece9"
                font.pixelSize: 12
            }

            MouseArea {
                id: goArea
                anchors.fill: parent
                hoverEnabled: true
                onClicked: BrowserTabs.navigate(address.text)
            }
        }

        Rectangle {
            id: addressBox
            anchors.left: forwardButton.right
            anchors.leftMargin: 8
            anchors.right: goButton.left
            anchors.rightMargin: 8
            anchors.verticalCenter: parent.verticalCenter
            height: 28
            radius: 6
            color: "#1b1b19"

            TextInput {
                id: address
                anchors.fill: parent
                anchors.leftMargin: 8
                anchors.rightMargin: 8
                verticalAlignment: TextInput.AlignVCenter
                color: "#ecece9"
                selectionColor: "#F45084"
                font.pixelSize: 13
                clip: true
                onAccepted: BrowserTabs.navigate(address.text)
            }
        }
    }

    Connections {
        target: BrowserTabs
        function onActiveMetaChanged() {
            if (!address.activeFocus) {
                address.text = BrowserTabs.activeUrl;
            }
        }
    }

    CefView {
        id: web
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: toolbar.bottom
        anchors.bottom: parent.bottom
        focus: true

        Component.onCompleted: {
            BrowserTabs.setParentHandle(web.windowId());
            BrowserTabs.setViewSize(width, height);
            var urls = initialTabs.length > 0 ? initialTabs : ["https://example.com"];
            for (var i = 0; i < urls.length; ++i) {
                BrowserTabs.createTab(urls[i]);
            }
        }
    }
}
