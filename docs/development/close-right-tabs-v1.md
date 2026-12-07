# Close tabs to the right v1

## Evidence and behavior

WindTerm 2.7.0's published README lists a “closing tabs to the right” feature. The supplied evidence is a public feature statement; no WindTerm runtime or GUI sample was run, so its menu location, wording, selection rules, and close timing are not known.

This project adds a context-menu action to the terminal tab bar. The selected tab at menu invocation is the anchor and remains open. On action, the app snapshots the stable `WorkspaceTab` UUIDs to its right. It requests close for one captured UUID at a time through the existing `closeWorkspaceTab` path, and advances only when that tab reports asynchronous retirement. Profile IDs are not used as identity, so repeated tabs of one profile remain distinct. Tabs already closing/retired are skipped. An empty target set is a no-op.

If the application close wave starts during this batch, queued IDs are discarded and the existing application close coordinator requests close for every remaining tab. The current in-flight tab continues closing; Stay never revives a session already asked to close. A repeated context action cannot start an overlapping batch. A missing/stale UUID is skipped without retargeting an index that may now refer to another tab.

Autosave snapshots exclude tabs that are closing or retired. Thus the currently retiring tab is not written back into `workspace-state.json`. Tabs queued behind the current close remain open until their own close request begins; if the process stops before then, those still-open tabs remain eligible for restore.

This is a clean-room project design and is not claimed to reproduce WindTerm's menu placement or runtime behavior. The action closes terminal tabs only; it does not close profiles, other tabs, or a tab group.

## Verification

`workspace-close-right-vectors` exercises first/middle/last anchors, empty targets, stale anchors, duplicate-profile tab instances with different UUIDs, sequential asynchronous retirement, tab index movement after an earlier tab is removed, repeated requests, application-close takeover, and autosave exclusion/selection fallback for a retiring tab. The vector calls the same controller used by MainWindow and injects its close callback; it does not instantiate the full MainWindow or execute native widgets on a desktop.

Linux offscreen/build and native Windows full-app build plus the fixed `close-right-tabs-v1` CTest selection are separate evidence. Windows run #39 on Windows Server 2022 compiled all application/test targets and passed only `workspace-close-right-vectors` (1/1). Full Windows regression, both ConPTY tests, desktop GUI acceptance, macOS, and WindTerm sample behavior remain unverified.
