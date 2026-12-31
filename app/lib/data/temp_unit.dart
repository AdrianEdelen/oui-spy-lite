// temp_unit.dart - temperatures in the app's Grove views in Fahrenheit (the default) or Celsius,
// the same as the linked Recon's screen (firmware lib/recon_shell/src/temp_unit.h). Kept in
// Settings (tempF); picked on a thermal camera's view (°F / °C), which puts it on the linked Recon
// too (`tempunit f|c`); taken from the Recon when it links and whenever it changes there (its
// `OK tempunit F|C`), so the two show one. The Recon's SENSOR lines carry Celsius: only what is
// shown changes.
import 'dart:async';

import 'package:flutter/foundation.dart';

import 'blue_modes.dart';
import 'settings.dart';

/// Fahrenheit (true, the default) or Celsius: what the Grove views draw temperatures in.
final tempFahrenheit = ValueNotifier<bool>(true);

/// Degrees C in the unit shown ([f]: Fahrenheit; null: the one picked).
double tempIn(double c, {bool? f}) => (f ?? tempFahrenheit.value) ? c * 9 / 5 + 32 : c;

/// A difference of [dc] degrees C in the unit shown.
double tempSpan(double dc, {bool? f}) => (f ?? tempFahrenheit.value) ? dc * 9 / 5 : dc;

/// The unit shown: °F or °C.
String tempUnit({bool? f}) => (f ?? tempFahrenheit.value) ? '°F' : '°C';

/// [c] degrees C (null, or not a number: none) as "72.3 °F" or "22.4 °C"; "--" for none.
String tempText(double? c, {bool? f}) =>
    c == null || !c.isFinite ? '--' : '${tempIn(c, f: f).toStringAsFixed(1)} ${tempUnit(f: f)}';

/// The Grove readings that are temperatures, in °C as the Recon sends them.
const tempKeys = {'t', 'obj', 'amb', 'tmax', 'tmin', 'tc', 'tp'};

/// The unit picked in the app (the thermal view's °F / °C): drawn at once, kept for the next launch
/// ([s]; none in a test that draws a view alone), and put on the linked Recon (`tempunit f|c`),
/// whose answer is then the unit the app already shows. [send] stands in for the linked Recon in a
/// test.
void pickTempUnit(Settings? s, bool f, {Future<bool> Function(String line)? send}) {
  _keep(s, f);
  unawaited((send ?? _toRecon)(ReconCmd.tempUnitSet(f)));
}

/// The linked Recon shows [f] (its answer when it links, its word when it changes there): the app
/// shows it too and keeps it.
void followReconTempUnit(Settings s, bool f) => _keep(s, f);

/// Asks the linked Recon which unit it shows; its answer comes back to [followReconTempUnit].
Future<bool> askReconTempUnit({Future<bool> Function(String line)? send}) => (send ?? _toRecon)(ReconCmd.tempUnit);

void _keep(Settings? s, bool f) {
  tempFahrenheit.value = f;
  if (s != null && s.tempF != f) {
    s.tempF = f;
    unawaited(s.save());
  }
}

/// A line for the linked board when it is a Recon (an OUI SPY has no screen); false with none.
Future<bool> _toRecon(String line) async => Board.I.family == BoardFamily.recon && await Board.I.send(line);
