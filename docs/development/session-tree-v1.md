# Session Tree v1

## Scope

The main window adds a Session Tree dock with two groups: **Saved profiles** and **Open tabs**. Existing `QTabWidget` pages and close buttons remain the terminal presentation and close mechanism. The tree is an ID-based navigation/controller surface, not a second session owner.

- Saved profile rows use `SessionProfile::id`; open-tab rows use `WorkspaceTab::id`. The tree resolves each callback against the current catalog/tab list, so a stale row identity is ignored.
- Selecting a saved profile updates the existing future-profile selector/form only. Single-click and double-click do not create or connect a session.
- **Open profile** is the sole tree action that opens a profile. MainWindow routes the selected stable ID through the production `SessionTreeOpenController`, applies dirty-form handling, re-resolves the profile ID, validates it with the same connectable-profile rules as Connect, then calls `createWorkspaceTab()` once. An invalid profile displays the validation error and creates no tab. The opened `WorkspaceTab` receives the immutable profile snapshot.
- Selecting an Open tabs row changes the current `QTabWidget` page only. It does not connect, reconnect, replace the profile snapshot, or change the future selected profile.
- Open-tab rows show Opening, Disconnected, Cancelling, Closing, or the current transport state. A Closing row remains until `WorkspaceTab` emits retirement after RX drain and worker shutdown; MainWindow then removes both the tree row and terminal tab.
- Closing tabs continue to occupy the existing eight-tab cap and remain in the profile-in-use check until retirement. A workspace close wave disables Open profile and Connect. Choosing Stay does not resume closing tabs or allow opening another tab until the close wave retires them.
- Profile CRUD stays in the existing Session Catalog dialog. Editing/deleting a profile cannot mutate the captured profile snapshot of an open tab; deleting remains blocked while any non-retired tab refers to the profile.

## Out of scope

No profile groups, drag/drop, inline tree editing, layout persistence/restoration, autoconnect, split panes, or new docking arrangements are added. The tree's dock is fixed to the left and uses `QDockWidget::NoDockWidgetFeatures`, so users cannot float, move, or close it; user layout serialization is not implemented.

## Verification

`session-tree-vectors` instantiates the production `SessionTreeWidget` and `SessionTreeOpenController` offscreen and drives real item selection and the Open profile button through the same controller MainWindow uses. It checks that single/double profile selection does not open, an invalid connectable profile reports its validation error without creating a tab, a valid profile invokes tab creation exactly once, tab selection dispatches only the tab ID, stale profile IDs cannot dispatch, the open button is disabled during a close wave, status values are displayed, and a Closing row remains until the model removes the retired tab. Existing workspace vectors cover the eight-tab cap, close-wave barrier, and profile-in-use policy.

Linux offscreen vectors and build do not establish native GUI appearance. Windows native build/CTest and desktop acceptance remain pending; macOS is retained as a later platform-validation target. WindTerm 2.7.0 public documentation is a capability reference only; the interaction details in this slice are this project's design and are not claimed as target parity.
