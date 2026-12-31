// A new version of the app, said at the top of the screen in the alert banner's own shape, green where an
// alert is pink: INSTALL right on it, what the download is doing under its name, and a cross that puts it
// away until the app is opened again (Settings > App has it all the same). Flat, and it pulses nothing: an
// alert wants to be seen first.
import 'package:flutter/material.dart';

import '../data/car_screen.dart';
import '../data/updater.dart';
import '../theme.dart';

class UpdateBanner extends StatelessWidget {
  const UpdateBanner({super.key});

  static const color = C.green;

  /// A car's screen shows none: the phone installs it, with the car standing.
  static bool get up => Updater.I.found != null && Updater.I.later != Updater.I.found!.build && !CarScreen.I.on;

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: Listenable.merge([Updater.I, CarScreen.I]),
    builder: (context, _) {
      if (!up) return const SizedBox.shrink();
      final u = Updater.I, r = u.found!;
      final wrong = u.state.startsWith('refused') || u.state == 'update failed';
      return Padding(
        padding: const EdgeInsets.fromLTRB(16, 0, 16, 8),
        child: RepaintBoundary(
          child: Container(
            decoration: BoxDecoration(
              color: color.withValues(alpha: 0.10),
              borderRadius: BorderRadius.circular(14),
              border: Border.all(color: color.withValues(alpha: 0.6)),
            ),
            child: Padding(
              padding: const EdgeInsets.fromLTRB(12, 10, 2, 10),
              child: Row(
                children: [
                  const Icon(Ph.downloadSimple, color: color, size: 20),
                  const SizedBox(width: 10),
                  Expanded(
                    child: Column(
                      crossAxisAlignment: CrossAxisAlignment.start,
                      children: [
                        Text(
                          'Version ${r.version} is out',
                          style: const TextStyle(fontFamily: sans, color: color, fontSize: 13.5, fontWeight: FontWeight.w600),
                        ),
                        const SizedBox(height: 1),
                        Text(u.said ?? 'Signed, from GitHub', style: T.meta.copyWith(color: wrong ? C.red : C.soft)),
                      ],
                    ),
                  ),
                  if (!u.busy)
                    TextButton(
                      onPressed: () => u.install(r),
                      child: Text(
                        Updater.iphone ? 'GET' : 'INSTALL',
                        style: const TextStyle(fontFamily: sans, color: color, fontWeight: FontWeight.w700),
                      ),
                    ),
                  IconButton(
                    tooltip: 'Later',
                    visualDensity: VisualDensity.compact,
                    icon: const Icon(Ph.x, size: 18, color: C.soft),
                    onPressed: u.putOff,
                  ),
                ],
              ),
            ),
          ),
        ),
      );
    },
  );
}
