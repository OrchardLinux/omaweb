// Every text field in Omaweb (the address field, prompt and sign-in). A
// TextInput, as under the Qt Quick Controls TextField of Omarchy A's shell,
// so it edits the same way: Qt's standard keys (Ctrl+Backspace/Delete
// delete a word, Ctrl+Left/Right jump a word, Home/End, Shift to select,
// Ctrl+A/C/X/V, Ctrl+Z and Ctrl+Shift+Z), mouse and touch selection with
// drag, a double tap selects a word, and input-method text (preedit) from
// the on-screen keyboard. On top of that:
//
//  - the caret is the design's 2 pt bar and blinks at the system rate
//    (Qt.styleHints.cursorFlashTime; 0 means it does not blink), showing
//    solid again whenever it moves or the text changes;
//  - Alt+Backspace/Delete and Alt+Left/Right do what Ctrl does (word
//    delete and word jump; with Shift, Alt+Left/Right select), as Option
//    does on a Mac keyboard;
//  - selectAllOnFocus (the address field): the tap that focuses the field
//    selects all of it, as browsers do; once focused, taps place the caret
//    and drags select as usual.
//
// It never opens or closes the on-screen keyboard itself. Like the shell's
// TextField, a tap on the focused field (its release) asks for the input
// panel again (Qt's text input does so with activeFocusOnPress), so after
// the keyboard was put away a tap brings it back; Omarchy A's keyboard
// service decides what to show.
//
// No dependency on the theme: callers give the colours (tests load it alone).
import QtQuick

TextInput {
    id: field

    property color caretColor: color
    property bool selectAllOnFocus: false

    // Where the word before or after position starts or ends: letters and
    // digits make a word; spaces and punctuation (/ . : ? & = -) part them,
    // as Qt's own word jumps do in an address.
    function wordStartBefore(position) {
        let i = position
        while (i > 0 && !field.isWordCharacter(field.text.charAt(i - 1)))
            --i
        while (i > 0 && field.isWordCharacter(field.text.charAt(i - 1)))
            --i
        return i
    }
    function wordEndAfter(position) {
        let i = position
        const n = field.text.length
        while (i < n && !field.isWordCharacter(field.text.charAt(i)))
            ++i
        while (i < n && field.isWordCharacter(field.text.charAt(i)))
            ++i
        return i
    }
    function isWordCharacter(c) {
        return c !== "" && (c.toLowerCase() !== c.toUpperCase() || (c >= "0" && c <= "9") || c === "_")
    }

    selectByMouse: true
    mouseSelectionMode: TextInput.SelectCharacters
    // Always: Qt asks for the input panel on the release of a tap on a
    // focused field only with it. The address field's first, focusing tap
    // goes to the select-all area below instead.
    activeFocusOnPress: true

    cursorDelegate: Rectangle {
        id: caret
        property bool lit: true
        width: 2
        color: field.caretColor
        visible: field.cursorVisible && lit
        Timer {
            id: blink
            interval: Math.max(50, Qt.styleHints.cursorFlashTime / 2)
            repeat: true
            running: field.cursorVisible && Qt.styleHints.cursorFlashTime > 0
            onTriggered: caret.lit = !caret.lit
            onRunningChanged: caret.lit = true
        }
        Connections {
            target: field
            function onCursorPositionChanged() { caret.lit = true; blink.restart() }
            function onTextChanged() { caret.lit = true; blink.restart() }
        }
    }

    Keys.onPressed: (event) => {
        // Alt (Option) word editing; Ctrl's is Qt's own.
        if ((event.modifiers & Qt.AltModifier) === 0 || (event.modifiers & (Qt.ControlModifier | Qt.MetaModifier)) !== 0)
            return
        const select = (event.modifiers & Qt.ShiftModifier) !== 0
        switch (event.key) {
        case Qt.Key_Backspace:
            if (field.selectedText !== "")
                field.remove(field.selectionStart, field.selectionEnd)
            else if (!field.readOnly)
                field.remove(field.wordStartBefore(field.cursorPosition), field.cursorPosition)
            event.accepted = true
            break
        case Qt.Key_Delete:
            if (field.selectedText !== "")
                field.remove(field.selectionStart, field.selectionEnd)
            else if (!field.readOnly)
                field.remove(field.cursorPosition, field.wordEndAfter(field.cursorPosition))
            event.accepted = true
            break
        case Qt.Key_Left:
        case Qt.Key_Right: {
            const forward = event.key === Qt.Key_Right
            const target = forward ? field.wordEndAfter(field.cursorPosition) : field.wordStartBefore(field.cursorPosition)
            if (select)
                field.moveCursorSelection(target, TextInput.SelectCharacters)
            else
                field.cursorPosition = target
            event.accepted = true
            break
        }
        }
    }

    // The address field: the tap that focuses it selects everything.
    MouseArea {
        anchors.fill: parent
        // Not field.activeFocus: after the window was inactive for a moment
        // a tap must place the caret, not select everything typed.
        enabled: field.selectAllOnFocus && !field.focus
        visible: enabled
        cursorShape: Qt.IBeamCursor
        onPressed: {
            field.forceActiveFocus(Qt.MouseFocusReason)
            field.selectAll()
        }
    }
}
