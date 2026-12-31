// The maps saved on this machine (data/saved_maps.dart): what each one is and how much room it takes; shown
// on the MAP tab, put on a card for a Recon, gone on with where it stopped, or removed. From Settings > Map
// and the page that makes them (map_maker_view.dart).
import 'dart:async';

import 'package:flutter/material.dart';

import '../data/desk.dart';
import '../data/map_area.dart';
import '../data/map_maker.dart';
import '../data/saved_maps.dart';
import '../data/sd_card.dart';
import '../main.dart' show BarPage;
import '../theme.dart';
import 'common.dart' show confirm;
import 'map_maker_view.dart';

/// Opens [SavedMapsView]. [onMaker]: over the page that makes maps, which is gone back to with a map.
Future<void> openSavedMaps(BuildContext context, {bool onMaker = false}) => Navigator.of(context).push(MaterialPageRoute<void>(builder: (_) => SavedMapsView(onMaker: onMaker)));

/// The MAP tab, with all of [a] on it.
void showSavedMap(BuildContext context, MapArea a) {
  showArea.value = null;
  showArea.value = a;
  Navigator.of(context).popUntil((r) => r.isFirst);
}

/// Settings > Map's row for them.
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
      title: 'Saved maps',
      subtitle: Text(SavedMaps.I.all.isEmpty ? 'None yet.' : savedMapsSay(), style: T.meta),
      onTap: () => openSavedMaps(context),
    ),
  );
}

/// "3 maps, 1.2 GB on this Mac"
String savedMapsSay() {
  final n = SavedMaps.I.all.length;
  return '$n map${n == 1 ? '' : 's'}, ${sizeText(SavedMaps.I.bytes)} on $thisMachine';
}

class SavedMapsView extends StatelessWidget {
  const SavedMapsView({super.key, this.onMaker = false});
  final bool onMaker;

  @override
  Widget build(BuildContext context) => BarPage(
    title: 'Saved maps',
    body: ListenableBuilder(
      listenable: Listenable.merge([SavedMaps.I, MapMaker.I]),
      builder: (context, _) {
        final l = SavedMaps.I.all;
        if (l.isEmpty) {
          return Empty(
            'No maps saved',
            icon: Ph.mapTrifold,
            body: 'Pick an area, and its satellite pictures are here with no internet.',
            action: Btn('Save a map', icon: Ph.plus, onTap: () => _make(context)),
          );
        }
        return SafeArea(
          top: false,
          child: ListView(
            padding: const EdgeInsets.fromLTRB(0, 4, 0, 16),
            children: [
              SectionHead(savedMapsSay(), top: 8),
              for (final m in l) _map(context, m),
            ],
          ),
        );
      },
    ),
  );

  Widget _map(BuildContext context, SavedMap m) {
    final k = MapMaker.I, j = m.job, mine = identical(j, k.job), at = mine && k.busy;
    final part = j.plan.tiles == 0 ? 0 : (m.settled * 100 / j.plan.tiles).floor();
    final (String how, Color color) = at
        ? ('${k.stage == MakerStage.writing ? 'Writing it' : 'Getting the pictures'}, ${(k.progress * 100).floor()}%', C.accent)
        : !m.whole
        ? ('Stopped at $part%', C.amber)
        : j.keep
        ? ("The app's map has it, with no internet", C.green)
        : ('For the card, ready to write', C.accent);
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
              ('Show', Ph.mapTrifold, C.accent, j.keep ? () => showSavedMap(context, j.area) : null),
              if (at)
                ('Open', Ph.eye, C.accent, () => _open(context, m))
              else if (m.whole)
                ('SD card', Ph.simCard, C.accent, CardReader.I.cannot != null || k.busy ? null : () => _open(context, m))
              else
                ('Carry on', Ph.play, C.accent, k.busy ? null : () => _open(context, m)),
              ('Remove', Ph.trash, C.red, at ? null : () => _remove(context, m)),
            ]),
          ],
        ),
      ),
    );
  }

  void _make(BuildContext context, {bool card = false}) => onMaker ? Navigator.of(context).pop() : unawaited(openMapMaker(context, card: card));

  // The page that makes maps, with this one on it.
  Future<void> _open(BuildContext context, SavedMap m) async {
    await MapMaker.I.open(m);
    if (context.mounted) _make(context, card: m.job.card);
  }

  Future<void> _remove(BuildContext context, SavedMap m) async {
    if (!await confirm(context, 'Remove ${m.job.name}?', 'Its pictures go from $thisMachine. A card it is on keeps it.', yes: 'Remove')) return;
    await MapMaker.I.remove(m);
  }
}
