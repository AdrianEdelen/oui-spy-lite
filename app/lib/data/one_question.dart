// Android shows one permission question at a time: a second one asked for while the first is up comes
// back with no answer, or never. At the first launch there can be two at once (notifications, and the
// location on a car's screen, which opens on the map), so each waits for the one before it.
import 'dart:async';

Future<void> _before = Future.value();

/// [ask]s once the question before it has its answer (or after a minute, should that never come).
Future<T> oneQuestion<T>(Future<T> Function() ask) {
  final mine = _before.timeout(const Duration(minutes: 1), onTimeout: () {}).then((_) => ask());
  _before = mine.then((_) {}, onError: (_) {});
  return mine;
}
