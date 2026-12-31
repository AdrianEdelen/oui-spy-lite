// Map camera controls for the car's DRIVE page. Keep the map itself available to
// gestures between the mileage readout and the keys, including on split screens.
import 'package:flutter/material.dart';

import '../data/wardrive.dart' show Wardrive;
import '../theme.dart';
import 'air_map.dart';
import 'adsb_module.dart';
import 'car_host.dart';
import 'freedriver_view.dart' show FreedriverCar;
import 'wardrive_view.dart' show WdMilesHud;
import 'wd_flag.dart' show WdMapPrefs;

enum _Camera { pan, lock, drive }

class CarMapControls extends StatelessWidget {
  const CarMapControls({super.key, this.full = false});
  final bool full;

  static final _changes = Listenable.merge([WdMapPrefs.I, TrafficAccess.controls, reconTheme]);

  // LAYERS and the top of the map show the same display switches.
  static List<({String word, IconData icon, bool on, Color color, VoidCallback onTap})> get filters {
    final pr = WdMapPrefs.I;
    tog(String word, IconData icon, bool on, Color color, void Function(WdMapPrefs) flip) =>
        (word: word, icon: icon, on: on, color: color, onTap: () => pr.set(flip));
    return [
      tog('WI-FI', Ph.wifiHigh, pr.wifi, C.sky, (p) => p.wifi = !p.wifi),
      tog('OPEN', Ph.lockOpen, pr.open, C.green, (p) => p.open = !p.open),
      tog('BLE', Ph.bluetooth, pr.ble, C.hot, (p) => p.ble = !p.ble),
      tog('OTHER', Ph.hexagon, pr.other, C.lime, (p) => p.other = !p.other),
      if (TrafficAccess.sea) (word: 'AIS', icon: Ph.boat, on: AirFeed.sea.show, color: C.cyan, onTap: () => toggleTraffic(TrafficSource.sea)),
      if (TrafficAccess.air) (word: 'ADS-B', icon: Ph.airplaneTilt, on: AirFeed.I.show, color: C.amber, onTap: toggleAircraft),
    ];
  }

  @override
  Widget build(BuildContext context) => Stack(
    children: [
      Positioned(
        top: 0,
        right: 0,
        left: 0,
        child: _MapHeader(full: full),
      ),
      Positioned(
        bottom: 0,
        left: 0,
        right: 0,
        child: LayoutBuilder(
          builder: (context, room) => ListenableBuilder(
            listenable: _changes,
            builder: (context, _) {
              final prefs = WdMapPrefs.I;
              final mode = !prefs.lock ? _Camera.pan : (prefs.drive ? _Camera.drive : _Camera.lock);
              const gaps = 3 * 6.0;
              // Keep the three camera keys at full width before enlarging the
              // square shortcuts. Narrow split views share what remains.
              final fd = (room.maxWidth - gaps - 3 * 76).clamp(40.0, 64.0);
              final width = ((room.maxWidth - gaps - fd) / 3).clamp(0.0, 76.0);
              Widget choice(_Camera value, String word, String label, IconData icon) => _MapKey(
                key: ValueKey('car-camera-${value.name}'),
                icon: icon,
                word: word,
                label: label,
                width: width,
                selected: mode == value,
                onTap: () {
                  if (mode == value) return;
                  prefs.set((p) {
                    p.lock = value != _Camera.pan;
                    p.drive = value == _Camera.drive;
                  });
                },
              );
              return Row(
                children: [
                  choice(_Camera.pan, 'PAN', 'Pan freely', Ph.arrowsOutCardinal),
                  const SizedBox(width: 6),
                  choice(_Camera.lock, 'LOCK', 'Center on me, north up', PhF.navigationArrow),
                  const SizedBox(width: 6),
                  choice(_Camera.drive, 'DRIVE', 'Center on me, heading up', PhF.steeringWheel),
                  const Spacer(),
                  // FREEDRIVER's car, the wardrive map's own (top left on the phone): a tap switches CHECK, held it
                  // opens the list (Android Auto gives no held finger: HOLD, then a tap)
                  const SizedBox(width: 6),
                  FreedriverCar(key: const ValueKey('car-map-freedriver'), size: fd),
                ],
              );
            },
          ),
        ),
      ),
    ],
  );
}

/// Leave the host's Back key clear when the map reaches either corner.
class _MapHeader extends StatelessWidget {
  const _MapHeader({required this.full});
  final bool full;

  @override
  Widget build(BuildContext context) {
    final mq = MediaQuery.of(context);
    final portrait = mq.size.width < mq.size.height;
    final host = CarHost.of(context);
    final left = portrait ? host.keyRoom(mq.devicePixelRatio, left: true) : 0.0;
    final right = full || portrait ? host.keyRoom(mq.devicePixelRatio, left: false) : 0.0;
    final miles = IgnorePointer(child: WdMilesHud(w: Wardrive.I, car: true));
    return Padding(
      padding: EdgeInsets.only(left: left, right: right),
      child: LayoutBuilder(
        builder: (context, room) {
          if (room.maxWidth < 456) {
            return Column(
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                const Align(alignment: Alignment.centerLeft, child: _FilterBar()),
                const SizedBox(height: 6),
                Align(alignment: Alignment.centerRight, child: FittedBox(fit: BoxFit.scaleDown, child: miles)),
              ],
            );
          }
          return Row(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              const Expanded(child: Align(alignment: Alignment.centerLeft, child: _FilterBar())),
              const SizedBox(width: 8),
              ConstrainedBox(constraints: const BoxConstraints(maxWidth: 208), child: FittedBox(fit: BoxFit.scaleDown, child: miles)),
            ],
          );
        },
      ),
    );
  }
}

/// The phone map's icon order, tint and underline, with larger touch targets.
class _FilterBar extends StatelessWidget {
  const _FilterBar();

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: CarMapControls._changes,
    builder: (context, _) => Material(
      key: const ValueKey('car-map-filters'),
      color: C.bg.withValues(alpha: 0.94),
      borderRadius: BorderRadius.circular(4),
      clipBehavior: Clip.antiAlias,
      child: SizedBox(
        width: 290,
        height: 56,
        child: Row(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            for (final item in CarMapControls.filters)
              Expanded(
                child: Semantics(
                  button: true,
                  label: item.word,
                  toggled: item.on,
                  child: InkWell(
                    key: switch (item.word) {
                      'ADS-B' => const ValueKey('car-map-adsb'),
                      'AIS' => const ValueKey('car-map-ais'),
                      _ => null,
                    },
                    onTap: item.onTap,
                    onLongPress: item.word == 'ADS-B' ? () => openAircraft(context) : item.word == 'AIS' ? () => openAircraft(context, marine: true) : null,
                    child: Ink(
                      decoration: BoxDecoration(
                        color: item.on ? item.color.withValues(alpha: 0.10) : null,
                        border: Border(bottom: BorderSide(color: item.on ? item.color : Colors.transparent, width: 3)),
                      ),
                      child: Icon(item.icon, size: 26, color: item.on ? item.color : C.silk),
                    ),
                  ),
                ),
              ),
          ],
        ),
      ),
    ),
  );
}

class _MapKey extends StatelessWidget {
  const _MapKey({super.key, required this.icon, required this.label, required this.onTap, required this.width, required this.word, required this.selected});
  final IconData icon;
  final String label;
  final VoidCallback onTap;
  final double width;
  final String word;
  final bool selected;

  @override
  Widget build(BuildContext context) {
    final ink = selected ? C.me : C.text;
    return Semantics(
      button: true,
      label: label,
      selected: selected,
      excludeSemantics: true,
      onTap: onTap,
      child: Material(
        color: C.bg.withValues(alpha: 0.94),
        animationDuration: Duration.zero,
        shape: RoundedRectangleBorder(
          borderRadius: BorderRadius.circular(4),
          side: selected ? BorderSide(color: ink, width: 2) : const BorderSide(color: C.silkLine),
        ),
        clipBehavior: Clip.antiAlias,
        child: InkWell(
          onTap: onTap,
          child: SizedBox(
            width: width,
            height: 64,
            child: Column(
              mainAxisAlignment: MainAxisAlignment.center,
              children: [
                Icon(icon, size: 26, color: ink),
                const SizedBox(height: 3),
                FittedBox(fit: BoxFit.scaleDown, child: Text(word, maxLines: 1, style: T.silk.copyWith(color: ink, fontSize: 15, height: 1.1, letterSpacing: 0.5))),
              ],
            ),
          ),
        ),
      ),
    );
  }
}
