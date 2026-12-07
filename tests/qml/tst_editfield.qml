// The text field Omaweb uses everywhere (qml/EditField.qml), driven with
// key and mouse events the way a person types, headless.
import QtQuick
import QtTest
import "../../qml"

Item {
    id: root
    width: 400
    height: 120

    Component {
        id: fieldComponent
        EditField {
            width: 360
            height: 40
            font.pixelSize: 14
        }
    }

    TestCase {
        name: "EditField"
        when: windowShown

        function make(text, selectAllOnFocus) {
            const field = createTemporaryObject(fieldComponent, root, { text: text, selectAllOnFocus: !!selectAllOnFocus })
            verify(field)
            return field
        }

        function caretOf(field) {
            for (let i = 0; i < field.children.length; ++i) {
                if (field.children[i].lit !== undefined)
                    return field.children[i]
            }
            return null
        }

        function test_ctrlWordDelete() {
            const field = make("hello world foo")
            field.forceActiveFocus()
            field.cursorPosition = field.length
            keyClick(Qt.Key_Backspace, Qt.ControlModifier)
            compare(field.text, "hello world ")
        }

        function test_altWordDelete() {
            const field = make("example.com/field-report")
            field.forceActiveFocus()
            field.cursorPosition = field.length
            keyClick(Qt.Key_Backspace, Qt.AltModifier)
            compare(field.text, "example.com/field-")
            keyClick(Qt.Key_Backspace, Qt.AltModifier)
            compare(field.text, "example.com/")
            field.cursorPosition = 0
            keyClick(Qt.Key_Delete, Qt.AltModifier)
            compare(field.text, ".com/")
        }

        function test_wordJumpsAndSelection() {
            const field = make("one two three")
            field.forceActiveFocus()
            field.cursorPosition = field.length
            keyClick(Qt.Key_Left, Qt.AltModifier)
            compare(field.cursorPosition, 8)
            keyClick(Qt.Key_Left, Qt.ControlModifier)
            compare(field.cursorPosition, 4)
            keyClick(Qt.Key_Right, Qt.AltModifier | Qt.ShiftModifier)
            compare(field.selectedText, "two")
            keyClick(Qt.Key_Home)
            compare(field.cursorPosition, 0)
            keyClick(Qt.Key_End, Qt.ShiftModifier)
            compare(field.selectedText, "one two three")
        }

        function test_selectAllCutPasteUndo() {
            const field = make("abc def")
            field.forceActiveFocus()
            keyClick(Qt.Key_A, Qt.ControlModifier)
            compare(field.selectedText, "abc def")
            keyClick(Qt.Key_X, Qt.ControlModifier)
            compare(field.text, "")
            keyClick(Qt.Key_Z, Qt.ControlModifier)
            compare(field.text, "abc def")
            keyClick(Qt.Key_Z, Qt.ControlModifier | Qt.ShiftModifier)
            compare(field.text, "")
            keyClick(Qt.Key_V, Qt.ControlModifier)
            compare(field.text, "abc def")
        }

        function test_typing() {
            const field = make("")
            field.forceActiveFocus()
            keySequence("h,i")
            keyClick(Qt.Key_Space)
            keyClick(Qt.Key_T)
            compare(field.text, "hi t")
        }

        function test_caretBlinks() {
            const field = make("abc")
            field.forceActiveFocus()
            const caret = caretOf(field)
            verify(caret)
            verify(caret.visible)
            const flash = Qt.styleHints.cursorFlashTime
            if (flash <= 0)
                skip("no blinking on this system")
            tryCompare(caret, "visible", false, flash * 2)
            tryCompare(caret, "visible", true, flash * 2)
            // A move shows it solid again.
            tryCompare(caret, "visible", false, flash * 2)
            keyClick(Qt.Key_Left)
            compare(caret.visible, true)
        }

        function test_firstTapSelectsAllSecondPlacesCaret() {
            const field = make("example.com/field-report", true)
            verify(!field.activeFocus)
            mouseClick(field, 40, field.height / 2)
            verify(field.activeFocus)
            compare(field.selectedText, "example.com/field-report")
            mouseClick(field, 40, field.height / 2)
            compare(field.selectedText, "")
            verify(field.cursorPosition > 0 && field.cursorPosition < field.length)
        }

        function test_tapOnFocusedFieldIsQtsOwn() {
            // After the focusing tap, taps go to Qt's text input, which asks
            // for the input panel again on release (as the shell's fields).
            const field = make("example.com", true)
            verify(field.activeFocusOnPress)
            mouseClick(field, 20, field.height / 2)
            verify(field.activeFocus)
            let overlay = null
            for (let i = 0; i < field.children.length; ++i) {
                if (field.children[i].containsMouse !== undefined)
                    overlay = field.children[i]
            }
            verify(overlay)
            verify(!overlay.enabled)
            mouseClick(field, 20, field.height / 2)
            verify(field.activeFocus)
            compare(field.selectedText, "")
        }

        function test_doubleClickSelectsWord() {
            const field = make("alpha beta gamma")
            field.forceActiveFocus()
            const x = field.positionToRectangle(7).x
            mouseDoubleClickSequence(field, x, field.height / 2)
            compare(field.selectedText, "beta")
        }

        function test_dragSelects() {
            const field = make("alpha beta gamma")
            field.forceActiveFocus()
            const from = field.positionToRectangle(0).x + 1
            const to = field.positionToRectangle(5).x
            mouseDrag(field, from, field.height / 2, to - from, 0)
            compare(field.selectedText, "alpha")
        }
    }
}
