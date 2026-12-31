// What each console command needs granted over MCP (reconCommandNeeds, data/mcp_app_tools.dart),
// against the fixture the Recon's firmware is checked against too
// (firmware/oui-spy-recon-blue/test/host/fixtures/mcp_needs.tsv, test/host/mcp_grants_test.cpp):
// the app and the Recon refuse the same calls.
import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/mcp_app_tools.dart';
import 'package:ouispy_mesh/data/mcp_grants.dart';

void main() {
  test('reconCommandNeeds matches the firmware fixture', () {
    final f = File('../firmware/oui-spy-recon-blue/test/host/fixtures/mcp_needs.tsv');
    expect(f.existsSync(), isTrue, reason: 'the shared fixture is there');
    var rows = 0;
    for (final line in f.readAsLinesSync()) {
      if (line.startsWith('#')) continue;
      final tab = line.lastIndexOf('\t');
      if (tab < 0) continue;
      final cmd = line.substring(0, tab), want = line.substring(tab + 1);
      final needs = reconCommandNeeds(cmd);
      final got = [for (final g in mcpGrants) if (needs.contains(g.key)) g.key];
      expect(got.isEmpty ? '-' : got.join(','), want, reason: "'$cmd'");
      rows++;
    }
    expect(rows, greaterThanOrEqualTo(70));
  });
}
