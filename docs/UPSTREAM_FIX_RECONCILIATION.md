# Upstream fix and downstream patch reconciliation — 2026-12-03 JST

Do not equate a compatible DLL with a necessary DLL. Frozen patched 1.28.8 and patched 1.28.9 are comparison controls only. The release target is the smallest justified downstream change set on the newest compatible stable stack. Before adopting any carried patch, inspect upstream stable and development branches, issue/MR status, security changes, exact source, then compare stock and candidate under identical regressions. Drop redundant patches; rework overlapping patches against the latest source; retain only measured necessary changes. No host/production approval.

## GStreamer videorate

1.28.9 released 2026-11-06: https://gstreamer.freedesktop.org/releases/1.28/ . Official 1.28 branch and 1.28.8/9 source blob d0c1dcfa5a904d568d4063c1f893aa2b2541a2e0. Direct GitHub connector verified 6f1a3b784c1d6667e8689c1d4ff30ea0b18796b4 source blob 88dfe75a5e025009f5a6e81e77ef7b3598190878; main source blob 624eae853dd5202577709c6c9010cb2587694ef4. Compare API shows divergence, and stable branch blob unchanged; no evidence this series is in current stable branch. Main history has ordered changes:
- 2026-11-17: 8926268b12c756f105f8e930ff5ec5cf5be3d1c5 reverse early output; 6816c4076fd498eabaa30fe4d08954383efe54de max-duplication-time output timing; 6f1a3b784c1d6667e8689c1d4ff30ea0b18796b4 EOS/segment duplicate and open-ended fill; 822d9c77582f8ed5c07892df983adf6950229af9 non-flush segment freeze; 76e0251bbb576c0d8d7dba050fea5d3c28ffeb88 reverse-related segment timing. MR https://gitlab.freedesktop.org/gstreamer/gstreamer/-/merge_requests/12710 (web inaccessible; mirrored commits verified).
- 2026-11-18: 12f0495448950de11f4b9cab3f2d30cb17f1b32f reverse boundary.
- 2026-11-24: e80a1327fda2445f75ae6417c2b950aa9f3a69c2 variable rate check; dcd21378be7edd301ef6bc525c2deb6d174dfc85 first-buffer hold; dff0f05722c1c850be8efdc523ca38065e14656e caps rollback; 4c756e495dce9ba752be6c32c85894bf07057513 slot shift.

https://github.com/GStreamer/gstreamer/commit/6f1a3b784c1d6667e8689c1d4ff30ea0b18796b4
https://github.com/GStreamer/gstreamer/commit/6816c4076fd498eabaa30fe4d08954383efe54de

Directly overlaps T07 mechanism. Pause additional independent EOS suppression production implementation. Existing fixture and admission identity evidence are valuable as independent upstream regression oracles. Important: stock replay golden expectations assume old bugs; new upstream output must be assessed using admitted ID preservation, output grid, duration coverage and source gap, not require old defects. Upstream gap fix describes first tick AFTER gap, whereas observed lost ID before gap may have a separate mechanism. Do not assume full T07 solved. Compare original stock, upstream source candidate without downstream guard, and only needed residual changes, including ordinary A/V, MP4, EOS and common three-track boundary. No blindly cherry-picking master or copying master DLL. New CI checks full ordered patches for clean application to 1.28.9 disposable source (no build); if conflict, review dependencies and upstream backport availability. No automatic adoption.

## GLib/GIO

Official stable 2.90.2 (2026-11-25) https://download.gnome.org/sources/glib/2.90/ ; both stock SDKs actually contain 2.82.4. Direct source review 2.82.4 vs 2.90.2:
- gwin32appinfo.c blobs f2b9cf346a18e4a525885fbd49f8bf77dc973bb5 / cee2cb6677bfc788a905fd8bf416fb9fb324b3cf. Both retain strong ShellVerb app field, clear_object, 3 app_rec and 6 handler_verb strong-ref assignments. No weak-ref-set counterpart at that field. Static evidence of retained relevant pattern, not proof of same runtime leak or that old patch is safe.
- gwin32registrykey.c blobs bd83b38b5ec0de126e94fd3b8b2372c492f0fc5d / 02bf3d5739cd74917d8dee5a70a992b8586cb3c7. Both retain constructor g_wcsdup(path,-1) into path-utf16 and property setter g_wcsdup(path_w,-1); pointer property contract present. Relevant redundant allocation pattern retained, runtime not revalidated.
- gwin32packageparser.c also differs (a73dbba642c842606e30e6cf6cf339264fd18e70 / 5938498a962eb2630a1b70dfdb294b03b510c715). Do not blindly apply cache/WinRT/watcher changes. Need patch-by-patch review and Windows source-build comparisons, including security/ABI/CRT and actual resource event workloads.

Source refs https://github.com/GNOME/glib/blob/2.90.2/gio/gwin32appinfo.c and https://github.com/GNOME/glib/blob/2.90.2/gio/gwin32registrykey.c . New preflight attempts the two existing strict patch scripts on disposable versioned sources, not runtime. Other patches remain unaudited. No production changes.
