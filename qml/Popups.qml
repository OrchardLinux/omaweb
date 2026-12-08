// Every pop-up a page can ask for (WebKit draws none of its own), as
// designed in expose.pen ("Omaweb pop-ups"): one full-window backdrop
// (Theme.backdrop) with the menu or dialog centred on it.
//
// Menus (App Menu style, 38 pt rows): <select> lists, the long-press menus
// for links and images, and the page menu (a long press on Reload). A tap picks and closes; a tap beside the menu
// closes it. Dialogs (banner-card style, 46 pt buttons, at most one accent
// button): alert, confirm, prompt, leave this page, HTTP sign-in, the file
// picker, permission requests and the missing video codecs notice. They
// close only through their buttons.
import QtQuick
import QtCore
import Qt.labs.folderlistmodel
import Omaweb

Item {
    id: popups

    required property WebView page

    // "", "select", "link", "image", "page", "script", "auth", "files",
    // "permission", "codecs"
    property string kind: ""
    readonly property bool menu: kind === "select" || kind === "link" || kind === "image" || kind === "page"
    readonly property bool open: kind !== ""

    // select
    property var options: []
    property bool multiple: false
    // link / image
    property string menuUri
    property string menuLink
    // script
    property string scriptKind
    property string scriptHost
    property string scriptMessage
    // auth
    property string authHost
    property string authRealm
    property bool authRetry
    // files
    property var accept: []
    property var recent: []
    property string folder: ""
    // permission
    property string permissionKind
    property string permissionHost
    // codecs: the optional video packages that are missing
    property var codecPackages: []
    readonly property string codecCommand: "sudo pacman -S " + codecPackages.join(" ")

    visible: open

    readonly property string home: StandardPaths.writableLocation(StandardPaths.HomeLocation).toString()

    function permissionText(kind, host) {
        switch (kind) {
        case "location": return qsTr("%1 wants to use your location").arg(host)
        case "notifications": return qsTr("%1 wants to show notifications").arg(host)
        case "camera": return qsTr("%1 wants to use your camera").arg(host)
        case "microphone": return qsTr("%1 wants to use your microphone").arg(host)
        case "camera-microphone": return qsTr("%1 wants to use your camera and microphone").arg(host)
        }
        return ""
    }

    signal closed()

    function close() {
        kind = ""
        popups.page.forceActiveFocus()
        closed()
    }

    // Beside a menu: close it. Beside a dialog: nothing; it needs an answer.
    function dismiss() {
        if (kind === "select")
            popups.page.closeOptionMenu()
        else if (kind === "link" || kind === "image" || kind === "page")
            close()
    }

    function showOptionMenu(items) {
        popups.options = items
        popups.multiple = false
        popups.kind = "select"
    }
    function showLinkMenu(uri) {
        popups.menuUri = uri
        popups.menuLink = uri
        popups.kind = "link"
    }
    function showImageMenu(uri, linkUri) {
        popups.menuUri = uri
        popups.menuLink = linkUri
        popups.kind = "image"
    }
    function showScriptDialog(kind, host, message, defaultText) {
        popups.scriptKind = kind
        popups.scriptHost = host
        popups.scriptMessage = kind === "leave" && message === "" ? qsTr("Leave this page? What you changed may not be saved.") : message
        promptField.text = defaultText
        popups.kind = "script"
        if (kind === "prompt")
            promptField.input.forceActiveFocus()
    }
    function showAuthentication(host, realm, retry) {
        popups.authHost = host
        popups.authRealm = realm
        popups.authRetry = retry
        userField.text = ""
        passwordField.text = ""
        popups.kind = "auth"
        userField.input.forceActiveFocus()
    }
    function showFileChooser(accept, multiple, recent) {
        popups.accept = accept
        popups.recent = recent
        popups.folder = recent.length === 0 ? popups.home : ""
        popups.kind = "files"
    }
    function showPageMenu() {
        popups.kind = "page"
    }
    function showMediaPlugins(packages) {
        popups.codecPackages = packages
        popups.kind = "codecs"
    }
    function showPermission(kind, host) {
        popups.permissionKind = kind
        popups.permissionHost = host
        popups.kind = "permission"
    }

    Connections {
        target: popups.page
        function onOptionMenuClosed() { if (popups.kind === "select") popups.close() }
        function onScriptDialogClosed() { if (popups.kind === "script") popups.close() }
        function onAuthenticationClosed() { if (popups.kind === "auth") popups.close() }
        function onFileChooserClosed() { if (popups.kind === "files") popups.close() }
        function onPermissionClosed() { if (popups.kind === "permission") popups.close() }
    }

    Rectangle {
        anchors.fill: parent
        color: Theme.backdrop
        MouseArea {
            anchors.fill: parent
            onClicked: popups.dismiss()
        }
    }

    Keys.onEscapePressed: {
        if (popups.menu)
            popups.dismiss()
        else if (popups.kind === "script")
            popups.page.answerScriptDialog(false)
        else if (popups.kind === "auth")
            popups.page.cancelAuthentication()
        else if (popups.kind === "files")
            popups.page.cancelFileChooser()
        else if (popups.kind === "permission")
            popups.page.answerPermission(false)
        else if (popups.kind === "codecs")
            popups.close()
    }

    // The folder listing exists only while the file chooser is open.
    readonly property var folderModel: folderInstantiator.object
    Instantiator {
        id: folderInstantiator
        active: popups.kind === "files"
        delegate: FolderListModel {
            folder: popups.folder !== "" ? popups.folder : popups.home
            showDirsFirst: true
            showDotAndDotDot: false
            showHidden: false
        }
    }

    // --- menus ---------------------------------------------------------------

    Rectangle {
        id: menuCard
        visible: popups.menu
        width: 240
        height: Math.min(menuColumn.implicitHeight + 12, popups.height - 32)
        anchors.centerIn: parent
        color: Theme.menu
        border.width: 1
        border.color: Theme.line
        MouseArea { anchors.fill: parent } // taps on the card stay on it

        Column {
            id: menuColumn
            x: 6
            y: 6
            width: parent.width - 12
            height: parent.height - 12

            // Long-press header: the address, then a hairline.
            Item {
                visible: popups.kind === "link" || popups.kind === "image"
                width: parent.width
                height: 31
                T {
                    x: 10
                    width: parent.width - 20
                    anchors.verticalCenter: parent.verticalCenter
                    font.pixelSize: 11
                    color: Theme.sec
                    elide: Text.ElideMiddle
                    text: popups.menuUri
                }
            }
            Rectangle {
                visible: popups.kind === "link" || popups.kind === "image"
                width: parent.width
                height: 1
                color: Theme.line
            }

            ListView {
                id: optionList
                visible: popups.kind === "select"
                width: parent.width
                height: Math.min(contentHeight, menuCard.height - 12 - (doneRow.visible ? doneRow.height : 0))
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                model: popups.kind === "select" ? popups.options : []
                onModelChanged: {
                    // The chosen option sits in the middle of a long list.
                    for (let i = 0; i < popups.options.length; ++i) {
                        if (popups.options[i].selected) {
                            Qt.callLater(optionList.positionViewAtIndex, i, ListView.Center)
                            break
                        }
                    }
                }
                delegate: MenuRow {
                    required property var modelData
                    required property int index
                    width: optionList.width
                    text: modelData.label
                    heading: modelData.group
                    enabled: modelData.enabled && !modelData.group
                    checked: modelData.selected
                    onClicked: {
                        if (popups.multiple) {
                            const copy = popups.options.slice()
                            copy[index] = Object.assign({}, copy[index], { selected: !copy[index].selected })
                            popups.options = copy
                        } else {
                            popups.page.chooseOption(index)
                        }
                    }
                }
            }
            // A list that allows several choices ends in Done.
            Item {
                id: doneRow
                visible: popups.kind === "select" && popups.multiple
                width: parent.width
                height: 56
                DialogButton {
                    x: 4
                    y: 6
                    width: parent.width - 8
                    primary: true
                    text: qsTr("Done")
                    onClicked: popups.page.closeOptionMenu()
                }
            }

            MenuRow {
                visible: popups.kind === "link"
                width: parent.width
                icon: "external-link"
                text: qsTr("Open")
                onClicked: {
                    // close() can unload this item: take what it needs first.
                    const page = popups.page
                    const uri = popups.menuLink
                    popups.close()
                    page.load(uri)
                }
            }
            MenuRow {
                visible: popups.kind === "link"
                width: parent.width
                icon: "link"
                text: qsTr("Copy link")
                onClicked: { popups.page.copyText(popups.menuLink); popups.close() }
            }
            MenuRow {
                visible: popups.kind === "image"
                width: parent.width
                icon: "image"
                text: qsTr("Open image")
                onClicked: {
                    const page = popups.page
                    const uri = popups.menuUri
                    popups.close()
                    page.load(uri)
                }
            }
            MenuRow {
                visible: popups.kind === "image"
                width: parent.width
                icon: "copy"
                text: qsTr("Copy image")
                onClicked: { popups.page.copyImage(popups.menuUri); popups.close() }
            }
            MenuRow {
                visible: popups.kind === "image"
                width: parent.width
                icon: "download"
                text: qsTr("Save image")
                onClicked: { popups.page.saveUri(popups.menuUri); popups.close() }
            }
            // page: desktop pages for this site (remembered per host)
            MenuRow {
                visible: popups.kind === "page" && popups.page.siteHost !== ""
                width: parent.width
                icon: "globe"
                text: qsTr("Desktop pages")
                detail: qsTr("on %1").arg(popups.page.siteHost)
                checked: popups.page.desktopPages
                onClicked: { popups.page.setDesktopPages(!checked); popups.close() }
            }
            // page: choices for every window
            MenuRow {
                visible: popups.kind === "page" && popups.page.webGPUAvailable
                width: parent.width
                icon: "code"
                text: qsTr("WebGPU (experimental)")
                checked: popups.page.webGPU
                onClicked: { popups.page.setWebGPU(!checked); popups.close() }
            }
            MenuRow {
                visible: popups.kind === "image" && popups.menuLink !== ""
                width: parent.width
                icon: "link"
                text: qsTr("Copy link")
                onClicked: { popups.page.copyText(popups.menuLink); popups.close() }
            }
        }
    }

    // --- dialogs -------------------------------------------------------------

    Rectangle {
        id: dialog
        visible: popups.open && !popups.menu
        width: Math.min(popups.width - 32, 380)
        height: dialogColumn.implicitHeight + 28
        anchors.centerIn: parent
        color: Theme.card
        border.width: 1
        border.color: Theme.cardBorder
        MouseArea { anchors.fill: parent }

        Column {
            id: dialogColumn
            x: 14
            y: 14
            width: parent.width - 28
            spacing: popups.kind === "files" ? 6 : 14

            // alert / confirm / prompt / leave
            T {
                visible: popups.kind === "script" && popups.scriptHost !== ""
                width: parent.width
                font.pixelSize: 11
                color: Theme.sec
                text: popups.scriptHost
            }
            T {
                visible: popups.kind === "script"
                width: parent.width
                wrapMode: Text.Wrap
                elide: Text.ElideNone
                maximumLineCount: 12
                text: popups.scriptMessage
            }
            DialogField {
                id: promptField
                visible: popups.kind === "script" && popups.scriptKind === "prompt"
                width: parent.width
                onAccepted: popups.page.answerScriptDialog(true, promptField.text)
            }
            ButtonPair {
                visible: popups.kind === "script"
                width: parent.width
                cancelText: popups.scriptKind === "alert" ? "" : popups.scriptKind === "leave" ? qsTr("Stay") : qsTr("Cancel")
                okText: popups.scriptKind === "leave" ? qsTr("Leave") : qsTr("OK")
                onCancel: popups.page.answerScriptDialog(false)
                onOk: popups.page.answerScriptDialog(true, promptField.text)
            }

            // HTTP sign-in
            Column {
                visible: popups.kind === "auth"
                width: parent.width
                spacing: 3
                T {
                    width: parent.width
                    font.bold: true
                    text: popups.authHost
                }
                T {
                    width: parent.width
                    font.pixelSize: 12
                    color: popups.authRetry ? Theme.red : Theme.sec
                    visible: text !== ""
                    text: popups.authRetry ? qsTr("Wrong user name or password") : popups.authRealm
                }
            }
            Column {
                visible: popups.kind === "auth"
                width: parent.width
                spacing: 8
                DialogField {
                    id: userField
                    width: parent.width
                    placeholder: qsTr("User name")
                    onAccepted: passwordField.input.forceActiveFocus()
                }
                DialogField {
                    id: passwordField
                    width: parent.width
                    placeholder: qsTr("Password")
                    echoMode: TextInput.Password
                    onAccepted: popups.page.authenticate(userField.text, passwordField.text)
                }
            }
            ButtonPair {
                visible: popups.kind === "auth"
                width: parent.width
                cancelText: qsTr("Cancel")
                okText: qsTr("Sign in")
                onCancel: popups.page.cancelAuthentication()
                onOk: popups.page.authenticate(userField.text, passwordField.text)
            }

            // permission
            Row {
                visible: popups.kind === "permission"
                width: parent.width
                spacing: 12
                Icon {
                    size: 20
                    name: ({ location: "map-pin", notifications: "bell", camera: "camera",
                             microphone: "mic", "camera-microphone": "camera" })[popups.permissionKind] || "globe"
                }
                T {
                    width: parent.width - 32
                    wrapMode: Text.Wrap
                    elide: Text.ElideNone
                    text: popups.permissionText(popups.permissionKind, popups.permissionHost)
                }
            }
            ButtonPair {
                visible: popups.kind === "permission"
                width: parent.width
                cancelText: qsTr("Don't allow")
                okText: qsTr("Allow")
                onCancel: popups.page.answerPermission(false)
                onOk: popups.page.answerPermission(true)
            }

            // codecs: the video needs GStreamer plugins that are not installed
            Row {
                visible: popups.kind === "codecs"
                width: parent.width
                spacing: 12
                Icon {
                    size: 20
                    name: "download"
                }
                T {
                    width: parent.width - 32
                    wrapMode: Text.Wrap
                    elide: Text.ElideNone
                    text: qsTr("Videos need codecs that are not installed. Install them with:")
                }
            }
            T {
                visible: popups.kind === "codecs"
                width: parent.width
                wrapMode: Text.WrapAnywhere
                elide: Text.ElideNone
                font.pixelSize: 12
                text: popups.codecCommand
            }
            ButtonPair {
                visible: popups.kind === "codecs"
                width: parent.width
                cancelText: qsTr("Copy command")
                okText: qsTr("OK")
                onCancel: { popups.page.copyText(popups.codecCommand); popups.close() }
                onOk: popups.close()
            }

            // file picker: recent files, then Files to browse folders
            Item {
                visible: popups.kind === "files"
                width: parent.width
                height: 19
                T {
                    width: parent.width
                    height: 15
                    font.pixelSize: 11
                    color: Theme.sec
                    elide: Text.ElideMiddle
                    text: popups.folder === "" || !popups.folderModel ? qsTr("RECENT FILES") : popups.folderModel.folder.toString().replace(/^file:\/\//, "")
                }
            }
            Repeater {
                model: popups.kind === "files" && popups.folder === "" ? popups.recent : []
                delegate: FileRow {
                    required property var modelData
                    width: dialogColumn.width
                    name: modelData.name
                    detail: modelData.folder
                    mimeType: modelData.mimeType
                    onClicked: popups.page.chooseFiles([modelData.path])
                }
            }
            Rectangle {
                visible: popups.kind === "files" && popups.folder === "" && popups.recent.length > 0
                width: parent.width
                height: 1
                color: Theme.line
            }
            FileRow {
                visible: popups.kind === "files" && popups.folder === ""
                width: parent.width
                name: qsTr("Files")
                iconName: "folio"
                chevron: true
                onClicked: popups.folder = popups.home
            }
            // One folder per page: up, its folders, the files the page takes.
            ListView {
                id: folderList
                visible: popups.kind === "files" && popups.folder !== ""
                width: parent.width
                height: Math.min(contentHeight, popups.height - 32 - 28 - 19 - 6 - 46 - 6 - 6 - 12)
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                // Only while browsing: a hidden picker lists no folder.
                model: popups.kind === "files" && popups.folder !== "" ? popups.folderModel : null
                header: FileRow {
                    width: folderList.width
                    visible: !!popups.folderModel && popups.folderModel.folder.toString() !== "file:///"
                    height: visible ? 52 : 0
                    name: ".."
                    iconName: "folder"
                    onClicked: popups.folder = popups.folderModel.parentFolder.toString()
                }
                delegate: FileRow {
                    required property string filePath
                    required property string fileName
                    required property bool fileIsDir
                    required property url fileUrl
                    readonly property bool shown: fileIsDir || popups.page.accepts(popups.accept, filePath)
                    width: folderList.width
                    visible: shown
                    height: shown ? 52 : 0
                    name: fileName
                    iconName: fileIsDir ? "folder" : ""
                    mimeType: fileIsDir ? "" : popups.page.mimeTypeOf(filePath)
                    chevron: fileIsDir
                    onClicked: {
                        if (fileIsDir)
                            popups.folder = fileUrl.toString()
                        else
                            popups.page.chooseFiles([filePath])
                    }
                }
            }
            Item {
                visible: popups.kind === "files"
                width: 1
                height: 6
            }
            DialogButton {
                visible: popups.kind === "files"
                width: parent.width
                text: qsTr("Cancel")
                onClicked: popups.page.cancelFileChooser()
            }
        }
    }
}
