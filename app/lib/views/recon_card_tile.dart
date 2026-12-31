// The microSD card in the connected Recon's own slot: what is in it, and a tap has the Recon format it
// (data/recon_card.dart). In Settings > Map and on the Recon's page; greyed out with no Recon, as an OUI
// SPY has no slot. A card in a reader is formatted where maps are made for it (map_maker_view.dart).
import 'dart:async';

import 'package:flutter/material.dart';

import '../data/blue_modes.dart';
import '../data/recon_card.dart';
import '../theme.dart';
import 'common.dart';

class ReconCardTile extends StatefulWidget {
  const ReconCardTile({super.key, this.board});

  /// The board on the link, when not the app's own ([Board.I]).
  final Board? board;

  @override
  State<ReconCardTile> createState() => _ReconCardTileState();
}

class _ReconCardTileState extends State<ReconCardTile> {
  Board get b => widget.board ?? Board.I;
  ReconCard get card => b.ctl.sdCard;
  bool get _recon => b.attached && b.family == BoardFamily.recon;

  Timer? _later;
  bool _asked = false; // when the row came into sight
  bool _tapped = false, _looking = false;
  String _said = ''; // why a tap came to nothing

  @override
  void initState() {
    super.initState();
    b.addListener(_told);
    WidgetsBinding.instance.addPostFrameCallback((_) => _told());
  }

  @override
  void dispose() {
    b.removeListener(_told);
    _later?.cancel();
    super.dispose();
  }

  // the row came into sight, or a Recon linked up: what is in its slot, once
  void _told() {
    if (!mounted) return;
    if (!_recon) {
      _asked = false;
    } else if (!_asked) {
      _asked = true;
      if (!card.formatting) unawaited(b.sdCardAsk());
      _later?.cancel();
      _later = Timer(const Duration(seconds: 9), _told); // (no word by then: firmware from before it)
    }
    setState(() {});
  }

  /// What is in the slot now, asked and answered.
  Future<bool> _look() async {
    setState(() => _looking = true);
    final got = await b.sdCardLook();
    if (!mounted) return false;
    setState(() {
      _looking = false;
      if (!got) _said = 'The Recon did not answer: tap to ask again';
    });
    return got;
  }

  Future<void> _tap() async {
    if (_tapped || card.formatting) return;
    _tapped = true;
    _said = '';
    try {
      // the card that is in now, and not the one that was in when the row was drawn
      if (!await _look() || !mounted || !card.isIn || card.busy.isNotEmpty) return;
      final size = card.size, at = b.now;
      if (!await confirm(context, 'Format the card in the Recon?', 'Everything on this ${size.isEmpty ? '' : '$size '}card goes, for good: its maps, its captures and its logs. It is empty then, and ready.', yes: 'Format')) return;
      if (!mounted) return;
      if (b.now - at > 60) {
        // the question stood open for a while: the card may have been changed meanwhile
        if (!await _look() || !card.isIn) return;
        if (card.size != size) {
          setState(() => _said = 'Not formatted: another card is in its slot now, ${card.size}');
          return;
        }
      }
      await b.sdCardFormat();
    } finally {
      _tapped = false;
      if (mounted) setState(() {});
    }
  }

  @override
  Widget build(BuildContext context) {
    final c = card, on = _recon, old = on && c.silent(b.now), known = c.ts > 0;
    final (String text, Color? color) = !on
        ? (b.attached && b.ouiSpy ? 'The OUI SPY has no card slot' : 'No Recon connected', null)
        : old
        ? ('This Recon\'s firmware does not format cards yet: update it first', null)
        : c.formatting
        ? (c.says, null)
        : !known || _looking
        ? ('Asking the Recon', null)
        : _said.isNotEmpty
        ? (_said, C.amber)
        : c.ended == 'failed'
        ? ('Not formatted: ${c.whyText}', C.red)
        : c.ended == 'done'
        ? ('Formatted: ${c.size}, empty and ready', C.green)
        : c.isIn && c.busy.isNotEmpty
        ? ('${c.says}. Not now, ${c.busyText}', null)
        : c.isIn && !c.good
        ? (c.says, C.amber)
        : (c.says, null);
    return Tile(
      key: const ValueKey('recon-card'),
      off: !on || old,
      icon: Ph.eraser,
      color: on && !old ? C.accent : C.muted,
      title: 'Format the Recon\'s SD card',
      subtitle: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Text(text, style: T.meta.copyWith(color: color)),
          if (c.formatting) ...[
            const SizedBox(height: 6),
            ClipRRect(
              borderRadius: BorderRadius.circular(2),
              child: LinearProgressIndicator(value: c.pct / 100, minHeight: 6, color: C.accent, backgroundColor: C.silkLine),
            ),
          ],
        ],
      ),
      onTap: on && !c.formatting ? _tap : null,
    );
  }
}
