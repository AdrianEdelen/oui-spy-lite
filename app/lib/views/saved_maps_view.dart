// Saved offline map regions stored on this device.
import 'dart:async';

import 'package:flutter/material.dart';

import '../data/desk.dart';
import '../data/map_area.dart';
import '../data/map_maker.dart';
import '../data/saved_maps.dart';
import '../main.dart' show ReconPage;
import '../theme.dart';
import 'common.dart' show confirm;
import 'map_maker_view.dart';

/// Opens [SavedMapsView]. [onMaker]: over the map maker screen, pops back when resuming/creating.
Future<void> openSavedMaps(BuildContext context, {bool onMaker = false}) =>
    Navigator.of(context).push(MaterialPageRoute<void>(builder: (_) => SavedMapsView(onMaker: onMaker)));

/// Shows [a] on the Map tab.
void showSavedMap(BuildContext context, MapArea a) {
  showArea.value = null;
  showArea.value = a;
  Navigator.of(context).popUntil((r) => r.isFirst);
}

class SavedMapsTile extends StatefulWidget {
  const SavedMapsTile({super.key});
  @override
  State<SavedMapsTile> createState() => _SavedMapsTileState();
}

class _SavedMapsTileState extends State<SavedMapsTile> {
  @override
  void initState() {
    super.initState();
    unawaited(SavedMaps.I.load());
  }

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: Listenable.merge([SavedMaps.I, MapMaker.I]),
    builder: (context, _) => Tile(
      key: const ValueKey('saved-maps'),
      off: SavedMaps.I.all.isEmpty,
      icon: Ph.stack,
      color: C.accent,
      title: 'Offline Maps',
      subtitle: Text(SavedMaps.I.all.isEmpty ? 'None yet.' : savedMapsSay(), style: T.meta),
      onTap: () => openSavedMaps(context),
    ),
  );
}

String savedMapsSay() {
  final n = SavedMaps.I.all.length;
  return '$n map${n == 1 ? '' : 's'}, ${sizeText(SavedMaps.I.bytes)} on $thisMachine';
}

class SavedMapsView extends StatelessWidget {
  const SavedMapsView({super.key, this.onMaker = false});
  final bool onMaker;

  @override
  Widget build(BuildContext context) => ReconPage(
    title: 'Offline Maps',
    body: ListenableBuilder(
      listenable: Listenable.merge([SavedMaps.I, MapMaker.I]),
      builder: (context, _) {
        final l = SavedMaps.I.all;
        if (l.isEmpty) {
          return Empty(
            'No offline maps saved',
            icon: Ph.mapTrifold,
            body: 'Download a map region to view tiles without an internet connection.',
            action: Btn('Save a map', icon: Ph.plus, onTap: () => _make(context)),
          );
        }
        return ListView(
          padding: const EdgeInsets.fromLTRB(0, 4, 0, 16),
          children: [
            SectionHead(savedMapsSay(), top: 8),
            for (final m in l) _map(context, m),
          ],
        );
      },
    ),
  );

  Widget _map(BuildContext context, SavedMap m) {
    final k = MapMaker.I, j = m.job, mine = identical(j, k.job), at = mine && k.busy;
    final part = j.plan.tiles == 0 ? 0 : (m.settled * 100 / j.plan.tiles).floor();
    final (String how, Color color) = at
        ? ('${k.stage == MakerStage.writing ? 'Writing' : 'Downloading'}, ${(k.progress * 100).floor()}%', C.accent)
        : !m.whole
        ? ('Paused at $part%', C.amber)
        : ('Ready for offline use', C.green);
    return Padding(
      padding: const EdgeInsets.fromLTRB(12, 4, 12, 8),
      child: Panel(
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            Text(j.name, style: T.h2),
            const SizedBox(height: 2),
            Text('${j.area.sizeText}  ·  ${closeName(j.zoom)}  ·  ${sizeText(m.bytes)}', style: T.meta),
            const SizedBox(height: 2),
            Text(how, style: T.meta.copyWith(color: color)),
            const SizedBox(height: 10),
            ActionStrip([
              ('Show', Ph.mapTrifold, C.accent, j.keep && m.whole ? () => showSavedMap(context, j.area) : null),
              if (at)
                ('Open', Ph.eye, C.accent, () => _open(context, m))
              else if (!m.whole)
                ('Resume', Ph.play, C.accent, k.busy ? null : () => _open(context, m)),
              ('Remove', Ph.trash, C.red, at ? null : () => _remove(context, m)),
            ]),
          ],
        ),
      ),
    );
  }

  void _make(BuildContext context) =>
      onMaker ? Navigator.of(context).pop() : unawaited(openMapMaker(context, card: false));

  Future<void> _open(BuildContext context, SavedMap m) async {
    await MapMaker.I.open(m);
    if (context.mounted) _make(context);
  }

  Future<void> _remove(BuildContext context, SavedMap m) async {
    if (!await confirm(context, 'Remove ${m.job.name}?', 'Cached tiles will be deleted from $thisMachine.', yes: 'Remove')) return;
    await MapMaker.I.remove(m);
  }
}
