// Every pop-up a page can ask for (WebKit draws none of its own), as
// designed in expose.pen ("Omaweb pop-ups"): one full-window backdrop
// (Theme.backdrop) with the menu or dialog centred on it.
//
// Menus (App Menu style, 38 pt rows): <select> lists, the long-press menus
// for links and images, and the page options menu (the bar's page options
// button, expose.pen "Omaweb page options"). A tap picks and closes; a tap
// beside the menu closes it. Dialogs (banner-card style, 46 pt buttons, at
// most one accent button): alert, confirm, prompt, leave this page, HTTP
// sign-in, the file picker, permission requests and clearing every site's
// data. They close only through their buttons.
//
// The backdrop and each card fade in and out (130 ms, as the bar's buttons
// do); a menu that leads to a dialog fades into it over the backdrop. A
// card keeps what it showed while it fades out (menuKind, dialogKind), and
// closed() comes once the backdrop is gone.
import QtQuick
import QtCore
import Qt.labs.folderlistmodel
import Omaweb

Item {
    id: popups

    required property WebView page

    // "", "select", "link", "image", "page", "script", "auth", "files",
    // "permission", "clear-all"
    property string kind: ""
    readonly property bool menu: kind === "select" || kind === "link" || kind === "image" || kind === "page"
    readonly property bool open: kind !== ""
    // The last menu and the last dialog shown: what each card draws, also
    // while it fades out.
    property string menuKind: ""
    property string dialogKind: ""
    // What is on screen: the open pop-up, or the one fading out.
    property string lastKind: ""
    readonly property bool menuShown: lastKind === menuKind && menuKind !== ""
    // From kind itself: menu and open may not have followed it yet here.
    onKindChanged: {
        if (kind === "")
            return
        if (kind === "select" || kind === "link" || kind === "image" || kind === "page")
            menuKind = kind
        else
            dialogKind = kind
        lastKind = kind
    }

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

    opacity: open ? 1 : 0
    Behavior on opacity { NumberAnimation { duration: 130; easing.type: Easing.OutCubic } }
    visible: opacity > 0
    onOpacityChanged: if (opacity === 0 && !open) closed()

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

    // The backdrop has faded out (close()).
    signal closed()

    function close() {
        kind = ""
        popups.page.forceActiveFocus()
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
    function showClearAll() {
        popups.kind = "clear-all"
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
        else if (popups.kind === "clear-all")
            popups.close()
    }

    // The folder listing exists only while the file chooser is open.
    readonly property var folderModel: folderInstantiator.object
    Instantiator {
        id: folderInstantiator
        active: popups.dialogKind === "files"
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
        // From one card to the other over the backdrop; opening and closing
        // fade the whole pop-up instead.
        opacity: popups.menuShown ? 1 : 0
        Behavior on opacity {
            enabled: popups.opacity === 1
            NumberAnimation { duration: 130; easing.type: Easing.OutCubic }
        }
        visible: opacity > 0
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

            // Header: the address (long press) or the site (page options),
            // then a hairline.
            Item {
                visible: popups.menuKind === "link" || popups.menuKind === "image" || popups.menuKind === "page"
                width: parent.width
                height: 31
                T {
                    x: 10
                    width: parent.width - 20
                    anchors.verticalCenter: parent.verticalCenter
                    font.pixelSize: 11
                    color: Theme.sec
                    elide: Text.ElideMiddle
                    text: popups.menuKind === "page" ? popups.page.siteHost : popups.menuUri
                }
            }
            Rectangle {
                visible: popups.menuKind === "link" || popups.menuKind === "image" || popups.menuKind === "page"
                width: parent.width
                height: 1
                color: Theme.line
            }

            ListView {
                id: optionList
                visible: popups.menuKind === "select"
                width: parent.width
                height: Math.min(contentHeight, menuCard.height - 12 - (doneRow.visible ? doneRow.height : 0))
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                model: popups.menuKind === "select" ? popups.options : []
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
                visible: popups.menuKind === "select" && popups.multiple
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
                visible: popups.menuKind === "link"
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
                visible: popups.menuKind === "link"
                width: parent.width
                icon: "link"
                text: qsTr("Copy link")
                onClicked: { popups.page.copyText(popups.menuLink); popups.close() }
            }
            MenuRow {
                visible: popups.menuKind === "image"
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
                visible: popups.menuKind === "image"
                width: parent.width
                icon: "copy"
                text: qsTr("Copy image")
                onClicked: { popups.page.copyImage(popups.menuUri); popups.close() }
            }
            MenuRow {
                visible: popups.menuKind === "image"
                width: parent.width
                icon: "download"
                text: qsTr("Save image")
                onClicked: { popups.page.saveUri(popups.menuUri); popups.close() }
            }
            // page options: the site's version (phone by default), its
            // JavaScript (both remembered per site) and its data
            MenuRow {
                visible: popups.menuKind === "page"
                width: parent.width
                icon: "smartphone"
                text: qsTr("Phone version")
                checked: !popups.page.desktopPages
                onClicked: {
                    if (!checked)
                        popups.page.setDesktopPages(false)
                    popups.close()
                }
            }
            MenuRow {
                visible: popups.menuKind === "page"
                width: parent.width
                icon: "monitor"
                text: qsTr("Desktop version")
                checked: popups.page.desktopPages
                onClicked: {
                    if (!checked)
                        popups.page.setDesktopPages(true)
                    popups.close()
                }
            }
            Rectangle {
                visible: popups.menuKind === "page"
                width: parent.width
                height: 1
                color: Theme.line
            }
            MenuRow {
                visible: popups.menuKind === "page"
                width: parent.width
                icon: "code"
                text: qsTr("JavaScript")
                checked: popups.page.javascriptEnabled
                onClicked: { popups.page.toggleJavaScript(); popups.close() }
            }
            Rectangle {
                visible: popups.menuKind === "page"
                width: parent.width
                height: 1
                color: Theme.line
            }
            MenuRow {
                visible: popups.menuKind === "page"
                width: parent.width
                icon: "trash-2"
                text: qsTr("Clear data for this site")
                onClicked: { popups.page.clearSiteData(false); popups.close() }
            }
            MenuRow {
                visible: popups.menuKind === "page"
                width: parent.width
                icon: "trash-2"
                text: qsTr("Clear data for all sites")
                onClicked: popups.showClearAll()
            }
            MenuRow {
                visible: popups.menuKind === "image" && popups.menuLink !== ""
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
        opacity: popups.lastKind === popups.dialogKind && popups.dialogKind !== "" ? 1 : 0
        Behavior on opacity {
            enabled: popups.opacity === 1
            NumberAnimation { duration: 130; easing.type: Easing.OutCubic }
        }
        visible: opacity > 0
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
            spacing: popups.dialogKind === "files" ? 6 : 14

            // alert / confirm / prompt / leave
            T {
                visible: popups.dialogKind === "script" && popups.scriptHost !== ""
                width: parent.width
                font.pixelSize: 11
                color: Theme.sec
                text: popups.scriptHost
            }
            T {
                visible: popups.dialogKind === "script"
                width: parent.width
                wrapMode: Text.Wrap
                elide: Text.ElideNone
                maximumLineCount: 12
                text: popups.scriptMessage
            }
            DialogField {
                id: promptField
                visible: popups.dialogKind === "script" && popups.scriptKind === "prompt"
                width: parent.width
                onAccepted: popups.page.answerScriptDialog(true, promptField.text)
            }
            ButtonPair {
                visible: popups.dialogKind === "script"
                width: parent.width
                cancelText: popups.scriptKind === "alert" ? "" : popups.scriptKind === "leave" ? qsTr("Stay") : qsTr("Cancel")
                okText: popups.scriptKind === "leave" ? qsTr("Leave") : qsTr("OK")
                onCancel: popups.page.answerScriptDialog(false)
                onOk: popups.page.answerScriptDialog(true, promptField.text)
            }

            // HTTP sign-in
            Column {
                visible: popups.dialogKind === "auth"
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
                visible: popups.dialogKind === "auth"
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
                visible: popups.dialogKind === "auth"
                width: parent.width
                cancelText: qsTr("Cancel")
                okText: qsTr("Sign in")
                onCancel: popups.page.cancelAuthentication()
                onOk: popups.page.authenticate(userField.text, passwordField.text)
            }

            // permission
            Row {
                visible: popups.dialogKind === "permission"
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
                visible: popups.dialogKind === "permission"
                width: parent.width
                cancelText: qsTr("Don't allow")
                okText: qsTr("Allow")
                onCancel: popups.page.answerPermission(false)
                onOk: popups.page.answerPermission(true)
            }

            // clear-all: every site's cookies (logins), storage and cache
            T {
                visible: popups.dialogKind === "clear-all"
                width: parent.width
                wrapMode: Text.Wrap
                elide: Text.ElideNone
                lineHeightMode: Text.FixedHeight
                lineHeight: 19.6
                text: qsTr("Clear logins and site data for all sites?")
            }
            ButtonPair {
                visible: popups.dialogKind === "clear-all"
                width: parent.width
                cancelText: qsTr("Cancel")
                okText: qsTr("Clear")
                destructive: true
                onCancel: popups.close()
                onOk: { popups.page.clearSiteData(true); popups.close() }
            }

            // file picker: recent files, then Files to browse folders
            Item {
                visible: popups.dialogKind === "files"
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
                model: popups.dialogKind === "files" && popups.folder === "" ? popups.recent : []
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
                visible: popups.dialogKind === "files" && popups.folder === "" && popups.recent.length > 0
                width: parent.width
                height: 1
                color: Theme.line
            }
            FileRow {
                visible: popups.dialogKind === "files" && popups.folder === ""
                width: parent.width
                name: qsTr("Files")
                iconName: "folio"
                chevron: true
                onClicked: popups.folder = popups.home
            }
            // One folder per page: up, its folders, the files the page takes.
            ListView {
                id: folderList
                visible: popups.dialogKind === "files" && popups.folder !== ""
                width: parent.width
                height: Math.min(contentHeight, popups.height - 32 - 28 - 19 - 6 - 46 - 6 - 6 - 12)
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                // Only while browsing: a hidden picker lists no folder.
                model: popups.dialogKind === "files" && popups.folder !== "" ? popups.folderModel : null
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
                visible: popups.dialogKind === "files"
                width: 1
                height: 6
            }
            DialogButton {
                visible: popups.dialogKind === "files"
                width: parent.width
                text: qsTr("Cancel")
                onClicked: popups.page.cancelFileChooser()
            }
        }
    }

    // Fading out, it takes no more taps (and its rows keep their look).
    MouseArea {
        anchors.fill: parent
        visible: !popups.open
    }
}
