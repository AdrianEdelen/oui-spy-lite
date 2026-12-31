// TX fail on the Fleet card, explained: what a refusal is, why the board's radio refused (on
// firmware that says: link_counters.dart), and every link counter back to 0 with no restart.
import 'package:flutter/material.dart';

import '../data/link_counters.dart';
import '../theme.dart';
import 'common.dart' show dur;

/// How long the counters have run, and from what, in the card's and the sheet's words.
String countedText(TxFail t) {
  if (!t.meshUp) return 'mesh off';
  final c = t.counted;
  final from = t.sinceStart ? 'since start' : 'since cleared';
  return c == null ? from : '$from · ${dur(c)}';
}

/// The sheet, read live from [home] each time [live] changes (a TLM every 5 s, and one at once
/// after a clear). [clear] puts the counters back to 0 and returns null, or why it could not;
/// null when it cannot be done here, [noClear] saying why (the button greyed).
Future<void> txFailSheet(
  BuildContext context, {
  required Listenable live,
  required Map<String, dynamic> Function() home,
  Future<String?> Function()? clear,
  String noClear = '',
}) => showSheet<void>(
  context: context,
  backgroundColor: C.panel,
  // large text on a narrow phone: the sheet grows, and scrolls past the screen, rather than cut
  isScrollControlled: true,
  builder: (_) => TxFailView(live: live, home: home, clear: clear, noClear: noClear),
);

class TxFailView extends StatefulWidget {
  const TxFailView({super.key, required this.live, required this.home, this.clear, this.noClear = ''});
  final Listenable live;
  final Map<String, dynamic> Function() home;
  final Future<String?> Function()? clear;
  final String noClear;
  @override
  State<TxFailView> createState() => _TxFailViewState();
}

class _TxFailViewState extends State<TxFailView> {
  bool clearing = false;
  String? err;

  Future<void> _clear() async {
    setState(() {
      clearing = true;
      err = null;
    });
    final e = await widget.clear!();
    if (!mounted) return;
    setState(() {
      clearing = false;
      err = e;
    });
  }

  Widget _row(String key, String label, int v, String what, {Color? color}) => Padding(
    key: ValueKey(key),
    padding: const EdgeInsets.fromLTRB(16, 8, 16, 8),
    child: Row(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        SizedBox(
          width: 124,
          child: Padding(
            padding: const EdgeInsets.only(top: 2),
            child: Text(label.toUpperCase(), style: T.silk),
          ),
        ),
        // the count over what it means: a count of any length keeps its line
        Expanded(
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Text(
                '$v',
                style: T.code.copyWith(color: color ?? C.text, fontSize: 13.5, fontWeight: FontWeight.w600),
              ),
              const SizedBox(height: 2),
              Text(what, style: T.meta.copyWith(height: 1.4)),
            ],
          ),
        ),
      ],
    ),
  );

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: widget.live,
    builder: (context, _) {
      final t = TxFail(widget.home());
      final last = (t.lastErr ?? 0) == 0 ? null : espNowRefusal(t.lastErr!);
      final note = err != null
          ? 'Not cleared: $err'
          : widget.clear == null
          ? widget.noClear
          : 'Every link counter on the card back to 0, counting from now. No restart.';
      return SafeArea(
        child: SingleChildScrollView(
          child: Column(
            key: const ValueKey('txFail-sheet'),
            mainAxisSize: MainAxisSize.min,
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              Padding(
                padding: const EdgeInsets.fromLTRB(16, 4, 16, 12),
                child: Row(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Padding(
                      padding: const EdgeInsets.only(top: 2),
                      child: Icon(Ph.warning, size: 22, color: t.refused > 0 ? C.red : C.muted),
                    ),
                    const SizedBox(width: 12),
                    Expanded(
                      child: Column(
                        crossAxisAlignment: CrossAxisAlignment.start,
                        children: [
                          Row(
                            children: [
                              Text('TX fail', style: T.h2),
                              const SizedBox(width: 10),
                              Text(
                                '${t.refused}',
                                key: const ValueKey('txFail-n'),
                                style: T.code.copyWith(fontSize: 17, fontWeight: FontWeight.w600, color: t.refused > 0 ? C.red : C.text),
                              ),
                            ],
                          ),
                          const SizedBox(height: 2),
                          Text(t.meshUp ? 'Counted ${countedText(t)} · ${t.sent} sent' : 'The mesh is off: nothing is counted.', style: T.meta),
                        ],
                      ),
                    ),
                  ],
                ),
              ),
              const Divider(height: 1, color: C.silkLine),
              const Padding(
                padding: EdgeInsets.fromLTRB(16, 12, 16, 6),
                child: Text(
                  "Frames this board's radio turned away when the mesh went to send them. Each is tried "
                  '3 times, so one frame can count up to 3. A frame turned away never left the board: it '
                  'was not lost on the air.',
                  style: T.body,
                ),
              ),
              if (t.explained) ...[
                _row(
                  'txFail-update',
                  'Firmware update',
                  t.update,
                  'A node update this board was sending. Its chunks go out as fast as the radio takes '
                      'them, and the node asks again for any it missed.',
                ),
                _row(
                  'txFail-busy',
                  'Radio busy',
                  t.noRoom,
                  "No room in the driver's send buffer: the one radio shares its time with Bluetooth, "
                      'and a burst of frames waits its turn.',
                ),
                _row('txFail-other', 'Other', t.other, last == null ? 'None.' : 'Last: ${last.name}, ${last.means}.'),
                const Divider(height: 1, indent: 16, endIndent: 16, color: C.silkLine),
                _row(
                  'txFail-gaveup',
                  'Given up',
                  t.givenUp,
                  'Turned away all 3 tries, so never sent. What must arrive goes again: a detection '
                      "until the home acknowledges it, a command's or update's chunks when the node asks. "
                      'Drone reports, sightings and voice are best effort: the next one follows.',
                  color: t.givenUp > 0 ? C.red : null,
                ),
              ] else
                Padding(
                  key: const ValueKey('txFail-old'),
                  padding: const EdgeInsets.fromLTRB(16, 6, 16, 6),
                  child: Text(
                    t.ours
                        ? "This board's firmware counts them without saying why. Update its firmware to see "
                              'why here, and to clear them with no restart. A restart clears them.'
                        : "This board's firmware counts them without saying why. A restart clears them.",
                    style: T.meta,
                  ),
                ),
              const SizedBox(height: 6),
              const Divider(height: 1, color: C.silkLine),
              Padding(
                padding: const EdgeInsets.fromLTRB(16, 12, 16, 6),
                child: Btn(
                  clearing ? 'Clearing' : 'Clear counters',
                  key: const ValueKey('txFail-clear'),
                  icon: Ph.eraser,
                  expand: true,
                  color: C.text,
                  onTap: widget.clear == null || clearing ? null : _clear,
                ),
              ),
              if (note.isNotEmpty)
                Padding(
                  padding: const EdgeInsets.fromLTRB(16, 2, 16, 12),
                  child: Text(note, key: const ValueKey('txFail-note'), style: T.meta.copyWith(color: err != null ? C.red : null)),
                ),
            ],
          ),
        ),
      );
    },
  );
}
