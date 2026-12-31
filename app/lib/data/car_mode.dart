// Car mode (car_screen.dart), one switch in two places: here (Settings > Car) and on the Recon
// (SETTINGS > CAR MODE). Off until somebody switches it on.
//
// On a car's radio the two are kept the same: switched here it goes to the linked Recon
// (`carmode on|off`), switched there the app follows (its `OK carmode on|off`, asked at every link). What
// was switched while the other was away counts when they meet again: the app keeps what each Recon's was when
// the two last agreed, so it can tell which of them has changed since. One it meets for the first time: on, if
// either is. The Recon says the time with it, which a radio may have lost with the ignition (steady.dart).
//
// A phone goes by its own switch alone: a Recon left on for the car does not change the app in the hand.
// There Settings shows the Recon's switch beside the phone's own.
import 'dart:async';

import 'blue_modes.dart';
import 'car_screen.dart';
import 'settings.dart';
import 'steady.dart';

/// How long after a switch here the Recon's answers are not followed, in seconds: switched twice in a hurry, the
/// answer to the first would undo the second.
const carQuietS = 1.5;

/// The time that passes, by which that is kept: never the clock, which car mode itself may move. (A test's stands in.)
double Function() carClock = _ran;
double _ran() => SteadyClock.I.ran;
double _quietUntil = double.negativeInfinity;

/// What the linked Recon was told since it was asked last: told once, whatever it answers.
bool? _told;

/// Switched here: at once, kept for the next start, and on a car's radio put on the linked Recon.
/// [cable]: the Recon is on this device's USB. [send] stands in for the Recon in a test.
void pickCarMode(Settings s, bool on, {bool cable = false, Future<bool> Function(String line)? send}) {
  _told = null;
  _quietUntil = carClock() + carQuietS;
  _wear(s, on);
  if (CarScreen.I.facts.radio(cable: cable)) pickReconCarMode(on, send: send);
}

/// The Recon's own switch, from here: its answer comes back to [followReconCarMode].
void pickReconCarMode(bool on, {Future<bool> Function(String line)? send}) => unawaited((send ?? _toRecon)(ReconCmd.carModeSet(on)));

/// The CAR MODE of the Recon linked, [id], is [on]: its answer, or its word when it is switched there.
void followReconCarMode(Settings s, bool on, {required String id, bool cable = false, Future<bool> Function(String line)? send}) {
  if (!CarScreen.I.facts.radio(cable: cable)) return;
  final quiet = carClock() < _quietUntil;
  if (on != (s.carRecons[id] ?? false)) {
    // switched there since the two agreed, or taken from here
    s.carRecons[id] = on;
    if (quiet) {
      unawaited(s.save());
    } else {
      _wear(s, on);
    }
  } else if (on != CarScreen.I.on && !quiet && _told == null) {
    // switched here while it was away
    _told = CarScreen.I.on;
    pickReconCarMode(CarScreen.I.on, send: send);
  }
}

/// A link is up: the Recon is asked (with everything else, recon_sync.dart), and may be told again.
void reconCarModeAsked() => _told = null;

void _wear(Settings s, bool on) {
  s.carMode = on;
  unawaited(s.save());
  CarScreen.I.wear(on);
}

/// A line for the linked board when it is a Recon (an OUI SPY has no such switch); false with none.
Future<bool> _toRecon(String line) async => Board.I.family == BoardFamily.recon && await Board.I.send(line);
