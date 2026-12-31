// The app's fleet keys against the boards' rules (firmware/.../lib/oui_mesh/src/fleet_key.h and
// test/host/fleet_key_test.cpp): a made key's shape, accepted by `meshkey` (8-63, no spaces),
// every symbol at every place, two never the same; typed keys weak and strong as the board counts
// them (the same samples as the board's test).
import 'dart:math' as math;

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/fleet_key.dart';

void main() {
  test('a made key: its shape, made, strong, settable', () {
    final seen = <String>{};
    final at = List.generate(50, (_) => <String>{});
    for (var n = 0; n < 5000; n++) {
      final k = makeFleetKey();
      expect(k.length, 59);
      expect(isMadeFleetKey(k), isTrue, reason: k);
      expect(fleetKeyBits(k), 250);
      expect(fleetKeyWeak(k), isFalse);
      expect(k.contains(' '), isFalse);
      expect(seen.add(k), isTrue, reason: 'the same key twice');
      var s = 0;
      for (var i = 0; i < k.length; i++) {
        if ((i + 1) % 6 == 0) {
          expect(k[i], '-');
        } else {
          expect(fleetKeyAlphabet.contains(k[i]), isTrue);
          at[s++].add(k[i]);
        }
      }
    }
    for (final a in at) {
      expect(a.length, 32, reason: 'every symbol at every place');
    }
  });

  test('the alphabet: 32, none to read two ways', () {
    expect(fleetKeyAlphabet.length, 32);
    expect(fleetKeyAlphabet.split('').toSet().length, 32);
    for (final c in 'ilou'.split('')) {
      expect(fleetKeyAlphabet.contains(c), isFalse);
    }
  });

  test('a seeded generator makes the same key (the same draws)', () {
    expect(makeFleetKey(math.Random(7)), makeFleetKey(math.Random(7)));
  });

  test('not made: one off in every way', () {
    final k = makeFleetKey();
    expect(isMadeFleetKey(k.substring(0, 58)), isFalse);
    expect(isMadeFleetKey('${k}a'), isFalse);
    expect(isMadeFleetKey(k.toUpperCase()), k == k.toUpperCase());
    expect(isMadeFleetKey('${k.substring(0, 5)}a${k.substring(6)}'), isFalse);
    expect(isMadeFleetKey('${k.substring(0, 6)}o${k.substring(7)}'), isFalse);
    expect(isMadeFleetKey(''), isFalse);
  });

  test('typed keys: weak and strong as the board counts them', () {
    const weak = [
      'password',
      'password123',
      'Password123!',
      'Tr0ub4dor&3',
      'correcthorsebatterystaple',
      'ouispyfleet2026',
      'aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa',
      'abcdefghijklmnopqrstuvwxyz0123456789ABCDEFGHIJKLMNOPQRS',
      '12345678901234567890123456789012345678901234567890',
    ];
    const strong = ['Xq7#vN2\$pL9@wR4&kT8!mZ3*', 'f8Kd2QmZ7xLp4RtV9bNc6WsH3jYg5', 'k9x3m-a7d2q-z8w4e-r6t1y'];
    for (final k in weak) {
      expect(fleetKeyWeak(k), isTrue, reason: '$k: ${fleetKeyBits(k)} bits');
    }
    for (final k in strong) {
      expect(fleetKeyWeak(k), isFalse, reason: '$k: ${fleetKeyBits(k)} bits');
    }
    expect(fleetKeyWeak(''), isFalse);
  });
}
