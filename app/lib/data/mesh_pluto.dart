import 'dart:async';

import 'package:flutter/foundation.dart';

/// Cardputer inventory is refreshed every few seconds. A missing bridge
/// cannot report its own disconnect, so expire each node independently.
class MeshPluto {
  static final available = ValueNotifier(false);
  static final _leases = <String, Timer>{};

  static void Function(Uint8List)? onAircraft;

  static void report(String node, Object? status, [Object? air]) {
    _leases.remove(node)?.cancel();
    if (status == 1 || status == 2) {
      _leases[node] = Timer(const Duration(seconds: 7), () => report(node, 0));
    }
    available.value = _leases.isNotEmpty;
    if (_leases.containsKey(node) &&
        onAircraft != null &&
        air is String &&
        air.length <= 84 &&
        RegExp(r'^(?:[a-f0-9]{28}){1,3}$').hasMatch(air)) {
      final bytes = Uint8List(air.length ~/ 2);
      for (var i = 0; i < bytes.length; i++) {
        bytes[i] = int.parse(air.substring(i * 2, i * 2 + 2), radix: 16);
      }
      onAircraft?.call(bytes);
    }
  }

  static void clear() {
    for (final timer in _leases.values) {
      timer.cancel();
    }
    _leases.clear();
    available.value = false;
  }
}
