// The rules of the app's Android side that stand apart from Android, tried with the Kotlin compiler Gradle brings along
// (tool/kotlin_rules/run.sh): when a Recon that is plugged in opens the app over something else, and when the app goes
// over to Flutter's older way of drawing.
import 'dart:io';

import 'package:flutter_test/flutter_test.dart';

void main() {
  test('the rules of the Android side', () async {
    final r = await Process.run('bash', ['tool/kotlin_rules/run.sh']);
    if (r.exitCode == 77) return markTestSkipped('${r.stdout}'.trim());
    expect(r.exitCode, 0, reason: '${r.stdout}${r.stderr}');
    expect('${r.stdout}', allOf(contains('TripRule: '), contains('DrawRule: '), isNot(contains('FAIL'))));
  }, testOn: 'mac-os || linux', timeout: const Timeout(Duration(minutes: 3)));
}
