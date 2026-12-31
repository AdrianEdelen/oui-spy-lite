// A fleet key made at random, and how strong a typed one is: the boards' own rules
// (firmware/oui-spy-recon-blue/lib/oui_mesh/src/fleet_key.h), so a key made here is one the board
// knows as made, and a typed one is weak here when it is weak there.
//
// The fleet key seals every mesh frame, signs commands and offers firmware, all of it symmetric:
// a quantum computer halves its strength at most, so a key made at random (250 bits) stays out of
// reach, while a typed one is only as strong as it is hard to guess, and one recorded frame is
// enough to try guesses against at leisure.
//
// A made key: 50 characters of Crockford's base32 in lower case (no i, l, o or u: nothing to read
// two ways), ten groups of five joined by '-', 59 characters: every character is on the Recon's
// keyboard without SHIFT.

import 'dart:convert' show utf8;
import 'dart:math' as math;

const fleetKeyAlphabet = '0123456789abcdefghjkmnpqrstvwxyz';
const fleetKeyGroups = 10;
const fleetKeyGroup = 5;
const fleetKeyLength = fleetKeyGroups * fleetKeyGroup + fleetKeyGroups - 1; // 59
const fleetKeyMadeBits = fleetKeyGroups * fleetKeyGroup * 5; // 250
const fleetKeyStrongBits = 128;

/// A new key from the platform's secure random numbers (or [random], for tests).
String makeFleetKey([math.Random? random]) {
  final r = random ?? math.Random.secure();
  final b = StringBuffer();
  for (var i = 0; i < fleetKeyGroups * fleetKeyGroup; i++) {
    if (i > 0 && i % fleetKeyGroup == 0) b.write('-');
    b.write(fleetKeyAlphabet[r.nextInt(32)]);
  }
  return b.toString();
}

/// Whether [k] has a made key's shape.
bool isMadeFleetKey(String k) {
  if (k.length != fleetKeyLength) return false;
  for (var i = 0; i < k.length; i++) {
    final dash = (i + 1) % (fleetKeyGroup + 1) == 0;
    if (dash ? k[i] != '-' : !fleetKeyAlphabet.contains(k[i])) return false;
  }
  return true;
}

/// The key's bits, counted the boards' careful way (fleet_key.h fleet_key_bits): a made key's 250;
/// a typed one's characters times the bits of the set they come from, a character that repeats
/// the one before or follows on from it a quarter.
int fleetKeyBits(String k) {
  if (k.isEmpty) return 0;
  if (isMadeFleetKey(k)) return fleetKeyMadeBits;
  var lo = false, up = false, dig = false, oth = false;
  var quarters = 0;
  int? prev;
  // the bytes the board hashes (UTF-8), as it counts them
  for (final c in utf8.encode(k)) {
    if (c >= 0x61 && c <= 0x7A) {
      lo = true;
    } else if (c >= 0x41 && c <= 0x5A) {
      up = true;
    } else if (c >= 0x30 && c <= 0x39) {
      dig = true;
    } else {
      oth = true;
    }
    final run = prev != null && (c == prev || c == prev + 1 || c + 1 == prev);
    quarters += run ? 1 : 4;
    prev = c;
  }
  final pool = (lo ? 26 : 0) + (up ? 26 : 0) + (dig ? 10 : 0) + (oth ? 33 : 0);
  return (quarters / 4.0 * math.log(pool) / math.ln2).floor();
}

/// A key set (not empty) short of [fleetKeyStrongBits].
bool fleetKeyWeak(String k) => k.isNotEmpty && fleetKeyBits(k) < fleetKeyStrongBits;
