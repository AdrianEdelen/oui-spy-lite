import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

import '../data/car_screen.dart';
import '../theme.dart';

class AutoSetupTile extends StatefulWidget {
  const AutoSetupTile({super.key});

  @override
  State<AutoSetupTile> createState() => _AutoSetupTileState();
}

/// What the row says while Android Auto would pass the app over (car_screen.dart [CarFacts.tagged]): Android Auto
/// lists a Car App Library app only when Google's installer put it on with the store's name, and Unknown sources
/// never covers it. ADD TO CAR installs this app over itself that way (ApkInstaller 'car'); settings stay.
const untagged = 'Tap, then Install (or Update): Android puts this app on again the way Android Auto lists it. Settings stay. Then reconnect the car.';

/// The installer bridge (ApkInstaller.kt): 'car' installs this app over itself.
const _apk = MethodChannel('ouispy/apk');

class _AutoSetupTileState extends State<AutoSetupTile> {
  late final AppLifecycleListener _listener;
  bool _busy = false;
  bool _manual = false;
  String? _said;

  @override
  void initState() {
    super.initState();
    _listener = AppLifecycleListener(onResume: _refresh);
    _refresh();
  }

  Future<void> _refresh() async {
    await CarScreen.I.learn();
    if (mounted) setState(() => _manual = false);
  }

  @override
  void dispose() {
    _listener.dispose();
    super.dispose();
  }

  Future<void> _open() async {
    if (_busy) return;
    _busy = true;
    try {
      final opened = await CarScreen.I.openAutoSettings();
      if (mounted) setState(() => _manual = !opened);
    } finally {
      _busy = false;
    }
  }

  Future<void> _addToCar() async {
    if (_busy) return;
    _busy = true;
    try {
      final r = await _apk.invokeMethod<String>('car');
      if (mounted) {
        setState(() => _said = switch (r) {
              null => null,
              'permission' => 'Allow OUI SPY to install apps (the switch just opened), come back and tap again.',
              final String why => 'Not done: $why.',
            });
      }
    } on PlatformException catch (e) {
      if (mounted) setState(() => _said = 'Not done: ${e.message ?? e.code}.');
    } on MissingPluginException {
      if (mounted) setState(() => _said = 'Not done: no installer here.');
    } finally {
      _busy = false;
    }
  }

  @override
  Widget build(BuildContext context) {
    final facts = CarScreen.I.facts;
    final message = switch (facts) {
      _ when _manual => 'Search phone settings for Android Auto, then Customize launcher.',
      CarFacts(carService: false) => 'Android cannot find Recon’s car service. Check the installed build.',
      CarFacts(auto: false, carService: true) => 'Android Auto is missing or disabled. Check Apps in phone settings.',
      // not put on by Google's installer with the store's name: Android Auto passes the app over
      _ when !facts.tagged => _said ?? untagged,
      _ => 'Ready for the car. If Recon is not in the car\'s list: reconnect, then tick OUI-SPY Recon in Customize launcher.',
    };
    final add = !_manual && facts.carService != false && facts.auto && !facts.tagged;
    return Tile(
      icon: Ph.car,
      color: C.accent,
      title: add ? 'ADD TO CAR' : 'Set up Android Auto',
      subtitle: Text(message, style: T.meta),
      onTap: add ? _addToCar : _open,
    );
  }
}
