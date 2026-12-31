// The Devices tab's SDR: RX, the SDR itself (sdr_view.dart), or TX, the Recon's SIGGEN, its C5 as a
// test signal generator (siggen_view.dart), picked at the top. One C5 does either: it runs ESP-SDR
// for RX and its scanner for TX (SIGGEN is a test mode of the scanner). So picking TX lets the
// SDR's hold on the C5 go at once, with no keepalive left to take it back from a SIGGEN on the
// air (SdrSession.setTx), and TX opens straight to its controls while the scanner comes back
// (3.5 to 6 s; a START meanwhile waits for it, STARTING). Picking RX stops a SIGGEN that is on
// first, then the SDR takes the C5 back when its session is on, as after any time away.
//
// Both sides stay built, one hidden (an IndexedStack): the SDR keeps where it was tuned, and each
// side's own rules run on being shown or hidden (shown.dart): the SDR asks for its spectra only on
// view; SIGGEN stops when it is left.
import 'package:flutter/material.dart';

import '../data/blue_modes.dart';
import '../data/sdr.dart';
import '../data/siggen.dart';
import '../theme.dart';
import 'sdr_view.dart';
import 'pluto_direct.dart';
import 'pluto_bench.dart';
import 'siggen_view.dart';

/// TX picked on the SDR's screen (else RX); RX when the app starts. Kept while the app runs, so
/// the screen opens on the side it was left on (nothing sends until START).
final sdrTxPicked = ValueNotifier<bool>(false);

class SdrModule extends StatefulWidget {
  const SdrModule({super.key, this.board});

  /// The board to drive (tests); the app's board when null.
  final Board? board;

  @override
  State<SdrModule> createState() => _SdrModuleState();
}

class _SdrModuleState extends State<SdrModule> {
  bool direct = directPlutoSupported && !C5Gate.I.value, plutoTx = false;
  Board get b => widget.board ?? Board.I;
  late final SdrSession _session = b.sdrSession;

  @override
  void initState() {
    super.initState();
    sdrTxPicked.addListener(_picked);
    _session.setTx(sdrTxPicked.value);
  }

  @override
  void dispose() {
    sdrTxPicked.removeListener(_picked);
    // the SDR's views their own again (the view under this went, and its session with it)
    _session.setTx(false);
    super.dispose();
  }

  /// RX or TX picked. RX: a SIGGEN on (or on its way) stopped first, so its stop reaches the
  /// Recon before the SDR's `sdr on 30` takes the C5 back (the SDR view shown again asks it).
  void _picked() {
    if (!mounted) return;
    final tx = sdrTxPicked.value;
    if (!tx) {
      final g = b.ctl.siggen;
      if (g.want || g.onAir || g.starting) b.send(SiggenCmd.stop);
    }
    _session.setTx(tx);
    setState(() {});
  }

  @override
  Widget build(BuildContext context) {
    final tx = sdrTxPicked.value;
    final car = CarSplit.of(context);
    final usb = directPlutoSupported;
    final c5 = !usb || C5Gate.I.value;
    final pluto = usb && (direct || !c5);
    final pick = Seg<int>(
      key: const ValueKey('sdr-rxtx'),
      items: const [(0, 'RX'), (1, 'TX')],
      value: (pluto ? plutoTx : tx) ? 1 : 0,
      onChanged: (v) {
        if (pluto) {
          setState(() => plutoTx = v == 1);
        } else {
          sdrTxPicked.value = v == 1;
        }
      },
    );
    final radio = Seg<bool>(
      key: const ValueKey('sdr-radio'),
      items: const [(false, 'C5'), (true, 'Pluto')],
      off: {if (!c5) false},
      value: pluto,
      onChanged: (selected) {
        if (selected == pluto) return;
        if (selected) {
          _session.setOn(false);
          sdrTxPicked.value = false;
        }
        setState(() {
          direct = selected;
          plutoTx = false;
        });
      },
    );
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        if (usb || !car)
          Padding(
            padding: const EdgeInsets.fromLTRB(8, 6, 8, 0),
            child: Row(
              children: [
                if (usb) Expanded(flex: 3, child: radio),
                if (!car || pluto) ...[
                  const SizedBox(width: 6),
                  Expanded(flex: 2, child: pick),
                ],
              ],
            ),
          ),
        Expanded(
          child: pluto
              ? Stack(
                  fit: StackFit.expand,
                  children: [
                    IgnorePointer(
                      ignoring: plutoTx,
                      child: ExcludeFocus(
                        excluding: plutoTx,
                        child: PlutoDirect(board: widget.board),
                      ),
                    ),
                    if (plutoTx) const PlutoBench(),
                  ],
                )
              : IndexedStack(
                  index: tx ? 1 : 0,
                  children: [
                    SdrView(
                      board: widget.board,
                      legacySources: false,
                      lead: [if (car) pick],
                    ),
                    SiggenView(board: widget.board, lead: [if (car) pick]),
                  ],
                ),
        ),
      ],
    );
  }
}
