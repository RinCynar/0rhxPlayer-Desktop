import QtQuick
import rhx.theme 1.0

Item {
    id: cardRoot

    default property alias contentData: contentHost.data

    Rectangle {
        anchors.fill: parent
        radius: Theme.shapeLarge
        color: Theme.surfaceContainerLow
        border.width: 1
        border.color: Theme.outlineVariant
    }

    Item {
        id: contentHost
        anchors.fill: parent
    }
}
