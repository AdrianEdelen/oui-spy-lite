// Permission questions one at a time (data/one_question.dart): each once the one before has its answer.
import 'dart:async';

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/one_question.dart';

void main() {
  testWidgets('each waits for the one before, whatever came of it; one never answered holds them a minute', (t) async {
    final up = <String>[];
    final a = Completer<bool>(), b = Completer<bool>();
    final got = <Object>[];
    oneQuestion(() {
      up.add('notifications');
      return a.future;
    }).then(got.add);
    oneQuestion(() {
      up.add('location');
      return b.future;
    }).then(got.add, onError: got.add);
    oneQuestion(() {
      up.add('third');
      return Completer<bool>().future; // its answer never comes
    });
    oneQuestion(() async {
      up.add('fourth');
      return 'yes';
    }).then(got.add);
    await t.pump();
    expect(up, ['notifications']);
    a.complete(true);
    await t.pump();
    expect(up, ['notifications', 'location']);
    expect(got, [true]);
    b.completeError('refused');
    await t.pump();
    expect(up, ['notifications', 'location', 'third']);
    expect(got, [true, 'refused']);
    await t.pump(const Duration(seconds: 59));
    expect(up.last, 'third');
    await t.pump(const Duration(seconds: 2));
    expect(up.last, 'fourth');
    expect(got.last, 'yes');
  });
}
