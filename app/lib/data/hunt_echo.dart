// FOXHUNTER's report of the device it hunts: a detection line whose description is FOXHUNT
// TARGET (firmware mode_foxhunter.cpp fox_feed, raw/foxhunter.cpp: once a second while it hears
// its target; the mesh's det_kind.c DK_FOX, "a hunt, not a detection"). The app takes it as the
// hunt's echo, true only while the hunt runs, so it is never a detection: no row, no count, no
// device record or description from it, nothing on the maps, before, during or after a hunt (the
// user: "If we stop hunting a target it shouldn't still have the foxhunt target device"). Only
// its signal is kept, apart, as a reading of the hunt (model.dart Model.echoOf): FIND IT's from a
// Foxhunter elsewhere on the mesh. A real detection of the same device stays as it is.
bool isHuntEcho(Object? descr) => descr is String && descr.startsWith('FOXHUNT TARGET');
