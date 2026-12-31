// What the MCP tests share: a fake console link, and a Recon's MCP server answering over it
// the way the firmware does (rb_mcp.cpp): initialize, tools/list with its seven tools,
// tools/call, and -32001 for every request while MCP is switched off.
import 'dart:async';
import 'dart:convert';

import 'package:ouispy_mesh/data/mcp.dart';
import 'package:ouispy_mesh/data/usb_link.dart';

/// The Recon's tools, as its tools/list sends them.
final reconTools = (jsonDecode(r'''[
{"name":"recon_status","title":"Recon status","description":"Everything about the Recon now: node and uptime, the running mode, the mesh, the wardriver's counts and channels, GPS (the phone's or onboard), battery, the C5 co-processor, the phone's Bluetooth link and the screen theme. Start here.","inputSchema":{"type":"object","properties":{}}},
{"name":"recon_command","title":"Run a console command","description":"Runs one console command on the Recon and returns what it printed: anything a person can do. A command with no or wrong arguments prints its usage. Irreversible ones (wipe, rwipe, capdel, fw*, meshkey, ble forget) are refused unless a person allowed them.","inputSchema":{"type":"object","properties":{"command":{"type":"string","description":"The command line, e.g. \"wd on\" or \"uiopen dash 5\""}},"required":["command"]}},
{"name":"wardrive","title":"Wardriver","description":"Turns the wardriver on or off, sets its Wi-Fi channels, or reports it.","inputSchema":{"type":"object","properties":{"action":{"type":"string","enum":["status","on","off"]},"channels":{"type":"string","description":"Wi-Fi channels: all, 6, 1-6 or 1,6,11"}}}},
{"name":"open_app","title":"Open a screen","description":"Shows an app on the Recon's own screen. dash also takes a view.","inputSchema":{"type":"object","properties":{"app":{"type":"string","enum":["home","live","fpv","modes","pcap","dash","mesh","settings","about","wardrive","sensors","mcp"]},"view":{"type":"string","enum":["overview","alerts","devices","fleet","drones","map"]}},"required":["app"]}},
{"name":"grove_sensors","title":"Grove sensors","description":"What is plugged into the Recon's Grove port and its latest readings.","inputSchema":{"type":"object","properties":{}}},
{"name":"set_theme","title":"Screen theme","description":"Sets the Recon's screen colours: 1 RECON, 2 NEON, 3 SYNTH, 4 GRID, 5 MIAMI, 6 ICE (a number or a name).","inputSchema":{"type":"object","properties":{"theme":{"type":"string"}},"required":["theme"]}},
{"name":"identify","title":"Identify","description":"Flashes the Recon's LEDs and sounds its buzzer so a person can find it.","inputSchema":{"type":"object","properties":{"seconds":{"type":"integer","minimum":1,"maximum":120}}}}
]''') as List).cast<Map<String, dynamic>>();

List<McpTool> get reconToolList => [for (final t in reconTools) McpTool.fromJson(t)];

/// The Recon's instructions (rb_mcp.cpp), as its initialize answer carries them.
const reconSaysInstructions =
    "OUI SPY Recon: a handheld ESP32-S3 (screen, a long-range ESP-NOW mesh, the phone's Bluetooth link, GPS from the phone or onboard) "
    'with an ESP32-C5 co-processor. Start with recon_status.';

/// A console link with nothing on the other end: what was sent, and lines fed in by the test.
class FakeLink implements LineLink {
  final _l = StreamController<String>.broadcast();
  final _s = StreamController<bool>.broadcast();
  final sent = <String>[];
  bool up = true;
  @override
  String get name => 'OUI-SPY Recon fake';
  @override
  bool get open => up;
  @override
  Stream<String> get lines => _l.stream;
  @override
  Stream<bool> get state => _s.stream;
  @override
  Future<bool> start() async => true;
  @override
  Future<void> stop() async {}
  @override
  Future<void> send(String line) async => sent.add(line);
  void feed(String l) => _l.add(l);
  void drop() {
    up = false;
    _s.add(false);
  }
}

/// A Recon's MCP server: answers each JSON-RPC request line the way rb_mcp.cpp does. Tool
/// results come from [results] (by tool name, with the arguments), else a plain OK.
class ReconSim {
  ReconSim({this.on = true});
  bool on;
  final requests = <Map<String, dynamic>>[];
  final results = <String, String Function(Map<String, dynamic> args)>{};

  /// Methods it leaves unanswered (a lost line).
  final silent = <String>{};

  /// The client it answers, over a send that loops straight back.
  late final client = McpClient(send, timeout: const Duration(milliseconds: 300));

  Future<bool> send(String line) async {
    final m = (jsonDecode(line) as Map).cast<String, dynamic>();
    requests.add(m);
    final id = m['id'];
    if (id == null || silent.contains(m['method'])) return true; // a notification: nothing back
    final Map<String, dynamic> answer;
    if (!on) {
      answer = {
        'error': {'code': -32001, 'message': 'MCP is switched off on this Recon (SETTINGS > MCP, or the phone app)'},
      };
    } else {
      answer = switch (m['method']) {
        'initialize' => {
          'result': {
            'protocolVersion': '2025-06-18',
            'capabilities': {
              'tools': {'listChanged': false},
            },
            'serverInfo': {'name': 'oui-spy-recon', 'title': 'OUI SPY Recon', 'version': 'Nov 12 2026 13:55:08'},
            'instructions': reconSaysInstructions,
          },
        },
        'tools/list' => {
          'result': {'tools': reconTools},
        },
        'tools/call' => _call(m['params'] as Map),
        'ping' => {'result': <String, dynamic>{}},
        _ => {
          'error': {'code': -32601, 'message': 'Method not found'},
        },
      };
    }
    scheduleMicrotask(() => client.feed(jsonEncode({'jsonrpc': '2.0', 'id': id, ...answer})));
    return true;
  }

  Map<String, dynamic> _call(Map params) {
    final name = '${params['name']}';
    final args = (params['arguments'] as Map? ?? const {}).cast<String, dynamic>();
    final r = results[name];
    if (r == null && !reconTools.any((t) => t['name'] == name)) {
      return {
        'error': {'code': -32602, 'message': 'unknown tool'},
      };
    }
    final text = r?.call(args) ?? 'OK $name (done)';
    return {
      'result': {
        'content': [
          {'type': 'text', 'text': text},
        ],
        'isError': text.startsWith('ERR ') || text.startsWith('refused:'),
      },
    };
  }

  /// The tools/call requests, as (name, arguments).
  List<(String, Map<String, dynamic>)> get calls => [
    for (final r in requests)
      if (r['method'] == 'tools/call') ('${(r['params'] as Map)['name']}', ((r['params'] as Map)['arguments'] as Map).cast<String, dynamic>()),
  ];
}

/// What recon_status prints on a Recon that is wardriving (its verbs' own lines).
const reconStatusText = '''## status
OK status node 5D1E00 up 2h14m mode wardrive mesh remote ch4 lr250k
## mode
OK mode blue wardrive (Unified Blue)
## wd
OK wd off
WDST {"on":false,"wifi":214,"ble":37,"zb":3,"ch":"all","gps":"phone","fix":true}
## gps
GPSST {"src":"auto","use":"phone","fix":1,"lat":35.5951,"lon":-82.5515,"acc":6.1,"sats":0}
## bat
OK bat 3.94 V 78% not charging
## c5
OK c5 up fw 0.4.7 scanning wifi+ble+zb
## ble
OK ble on, 1 phone linked (bonded)
## theme
OK theme 2 NEON
## mcp
OK mcp on, irreversible commands blocked''';
