import 'package:flutter/foundation.dart';

import '../main.dart';
import 'local_mesh.dart';
import 'steady.dart';

/// A list as RFL or the dashboard give it, as rows: {t, id, d}.
List<Map<String, dynamic>> _sigRows(Object? o) => [
  for (final f in (o is List ? o : const []))
    if (f is Map) {'t': '${f['t'] ?? ''}'.toUpperCase(), 'id': '${f['id'] ?? ''}', 'd': '${f['d'] ?? ''}'},
];

/// A node's signature list as this phone last read it (null: never read).
Future<(List<Map<String, dynamic>>?, double?)> _nodeFilterList(String id) async {
  final link = App.I.link;
  if (link is LocalMesh) {
    final fs = link.store.filters;
    final l = fs[id] ?? fs[id.toUpperCase()];
    return (l == null ? null : _sigRows(l), null);
  }
  final j = await App.I.dash.getJson('/api/nodes/$id');
  final n = j is Map ? j['node'] : null;
  if (n is! Map || n['filters'] is! List) return (null, null);
  return (_sigRows(n['filters']), (n['filters_ts'] as num?)?.toDouble());
}

/// The last filter add this phone made (wardrive "add", Detect install, a node's own
/// filter screen), so one tap takes it back off the same nodes.
class FilterAdd {
  final List<String> nodes;
  final Map<String, List<Map<String, dynamic>>> filters; // per node: only what that add put there
  final String label;
  final double ts;
  const FilterAdd(this.nodes, this.filters, this.label, this.ts);
}

class FilterUndo extends ChangeNotifier {
  static final I = FilterUndo._();
  FilterUndo._();

  FilterAdd? last;
  bool busy = false;

  static String _key(Map f) => '${f['t']}|${'${f['id']}'.toUpperCase()}';

  /// Call before sending: each node's current list (when this phone has read it) so the
  /// undo only removes filters the add brought, never ones the node already had.
  Future<Map<String, List<Map<String, dynamic>>>> newOn(List<String> nodes, List<Map<String, dynamic>> fs) async {
    final out = <String, List<Map<String, dynamic>>>{};
    for (final id in nodes) {
      final (have, _) = await _nodeFilterList(id);
      final had = {for (final f in have ?? const <Map<String, dynamic>>[]) _key(f)};
      final add = [for (final f in fs) if (!had.contains(_key(f))) f];
      if (add.isNotEmpty) out[id] = add;
    }
    return out;
  }

  /// Remembers an add that went through, and puts up a toast with Undo on it.
  void record(Map<String, List<Map<String, dynamic>>> perNode, String label) {
    if (perNode.isEmpty) return;
    last = FilterAdd(perNode.keys.toList(), perNode, label, clockNow());
    notifyListeners();
    App.I.m.toastAction(label, 'Undo', undo);
  }

  /// Takes the last add back off every node it went to.
  Future<void> undo() async {
    final a = last;
    if (a == null || busy) return;
    busy = true;
    notifyListeners();
    var ok = 0;
    for (final id in a.nodes) {
      final fs = [for (final f in a.filters[id]!) {'t': f['t'], 'id': f['id'], 'd': ''}];
      final r = await App.I.link.nodeCmd(id, 'filters_del', {'filters': fs});
      if (r != null && r['ok'] != false) ok++;
    }
    busy = false;
    if (ok == a.nodes.length) last = null;
    notifyListeners();
    final m = App.I.m;
    m.toast(ok == a.nodes.length
        ? 'undone: ${a.label}'
        : 'undo reached $ok of ${a.nodes.length} nodes (a node keeps its last signature; offline nodes miss it)');
  }
}
