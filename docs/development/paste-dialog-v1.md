# Paste Dialog v1

## Contract

- The `Paste…` button is available only for the selected connected tab that can currently accept user input. It reads the system clipboard once when opened and retains that snapshot for the life of the dialog.
- The non-modal dialog shows a read-only multiline preview. CR, LF, and CRLF boundaries, tabs, C0/C1 controls, and DEL are shown with visible symbols; preview rendering never replaces or edits the retained payload.
- The complete UTF-8 encoding of the snapshot is limited to 65,536 bytes. Exactly 65,536 bytes is accepted. A larger snapshot is rejected in full; the UI says so and does not show a truncated preview or send a prefix. Empty content is an accepted no-op.
- Confirmation revalidates the captured tab identity, that it is still the selected workspace tab, and that it is connected, open, and writable. A switched, closed, disconnected, closing, or retired target is rejected; the text is never redirected to the new active tab.
- A valid confirmation sends the original `QString` through `WorkspaceTab::sendPasteText()` and the existing `TerminalWidget::sendPasteText()` path. UTF-8 encoding, CRLF/CR/LF-to-CR normalization, and bracketed-paste wrappers controlled by DEC private mode 2004 remain the existing terminal contract. Ctrl+V continues to bypass this dialog and keeps its existing behavior.
- The dialog itself does not log or persist clipboard text or preview contents. After confirmation, the existing Serial payload logger records the transmitted TX bytes if the user has enabled that logger; the dialog does not change that setting or logging behavior. The dialog does not place clipboard contents in profile/catalog settings or write them to disk.
- The UI is an original choice for this application. WindTerm 2.7.0 publicly names a Paste Dialog feature but supplies no target screenshot or interaction evidence here; parity is not claimed.

## Verification

`paste-dialog-vectors` is an offscreen Qt Widgets target covering confirmation, cancel, empty clipboard, visible multiline/control preview, exact snapshot retention after the clipboard changes, target switch and destruction, the 64 KiB boundary, oversize refusal without truncation, newline normalization, and bracketed paste. This target proves widget/helper behavior on the host where run. It does not prove native visual appearance or behavior on Windows/macOS; those require native GUI acceptance.
