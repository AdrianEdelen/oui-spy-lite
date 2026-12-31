// The probe database put in order (PCAP > Probes): the networks asked for by name (the most
// devices asking, asked for last, asked the most times, or by name) and the devices that asked
// (the most networks, heard last, the strongest, the most probes, or by maker). Pure functions
// over the devices; the screen works them out once per change of the database (Probes.rev),
// not per row.
import 'lookup.dart';
import 'probe_intel.dart';
import 'probes.dart';

/// How the networks are put in order: the most devices asking, asked for last, asked the most
/// times, or by name (A to Z).
enum NetSort { devices, recent, asked, name }

/// How the devices are put in order: the most networks asked for, heard last, the strongest
/// signal, the most probes, or by maker (A to Z, random addresses last).
enum DevSort { networks, recent, signal, probes, maker }

/// A network in the ranking: each device that asked for it by name, how many times they
/// asked in all, and when it was last asked for.
class NetRank {
  NetRank(this.ssid);
  final String ssid;
  final devs = <ProbeDev>[]; // each once, unranked ([askersOf] ranks them)
  int times = 0;
  double last = 0;
  bool _macHit = false; // a device asking for it has the search in its MAC

  /// How many devices asked for it.
  int get devices => devs.length;
}

/// A ranking: what the search lets through, first place first, out of [total] in all.
typedef Ranking<R> = ({List<R> list, int total});

/// Every network asked for by name, in [by]'s order: by default the one the most devices ask
/// for first; a tie goes to the one asked the most times, then the one asked for last, then by
/// name. With a search ([q], lower case) only the networks whose name has it, or that a device
/// whose MAC has it asked for; the counts are always every device's.
Ranking<NetRank> rankNetworks(Iterable<ProbeDev> devices, [String q = '', NetSort by = NetSort.devices]) {
  final byName = <String, NetRank>{};
  for (final d in devices) {
    final hit = q.isNotEmpty && d.mac.toLowerCase().contains(q);
    for (final e in d.ssids.entries) {
      final r = byName.putIfAbsent(e.key, () => NetRank(e.key));
      r.devs.add(d);
      r.times += e.value;
      final t = d.ssidLast[e.key] ?? d.last;
      if (t > r.last) r.last = t;
      if (hit) r._macHit = true;
    }
  }
  final list = [
    for (final r in byName.values)
      if (q.isEmpty || r._macHit || r.ssid.toLowerCase().contains(q)) r,
  ]..sort(_netOrder(by));
  return (list: list, total: byName.length);
}

int Function(NetRank, NetRank) _netOrder(NetSort by) => switch (by) {
  NetSort.devices => _netFirst,
  NetSort.recent => (a, b) => _then(b.last.compareTo(a.last), a, b, _netFirst),
  NetSort.asked => (a, b) => _then(b.times.compareTo(a.times), a, b, _netFirst),
  NetSort.name => (a, b) => _then(a.ssid.toLowerCase().compareTo(b.ssid.toLowerCase()), a, b, (x, y) => x.ssid.compareTo(y.ssid)),
};

int _then<T>(int c, T a, T b, int Function(T, T) next) => c != 0 ? c : next(a, b);

int _netFirst(NetRank a, NetRank b) {
  var c = b.devices.compareTo(a.devices);
  if (c == 0) c = b.times.compareTo(a.times);
  if (c == 0) c = b.last.compareTo(a.last);
  return c != 0 ? c : a.ssid.compareTo(b.ssid);
}

/// The devices that asked for networks by name ([all]: every device that asked, by name or
/// for any network), in [by]'s order: by default the one asking for the most networks first;
/// a tie goes to the one with the most probes, then the one heard last, then by MAC. With a
/// search ([q], lower case) only the devices it matches ([ProbeDev.matches]).
Ranking<ProbeDev> rankDevices(Iterable<ProbeDev> devices, [String q = '', DevSort by = DevSort.networks, bool all = false]) {
  var total = 0;
  final list = <ProbeDev>[];
  for (final d in devices) {
    if (!all && d.ssids.isEmpty) continue;
    total++;
    if (d.matches(q)) list.add(d);
  }
  if (by == DevSort.maker) {
    // each maker looked up once, not in every comparison
    final mk = {for (final d in list) d.mac: d.random ? null : makerOf(d.mac).toLowerCase()};
    list.sort((a, b) {
      final x = mk[a.mac], y = mk[b.mac];
      if (x != y) {
        if (x == null) return 1; // random addresses last
        if (y == null) return -1;
        final c = x.compareTo(y);
        if (c != 0) return c;
      }
      return _devFirst(a, b);
    });
  } else {
    list.sort(switch (by) {
      DevSort.recent => (a, b) => _then(b.last.compareTo(a.last), a, b, _devFirst),
      DevSort.signal => (a, b) => _then((b.rssi ?? -999).compareTo(a.rssi ?? -999), a, b, _devFirst),
      DevSort.probes => (a, b) => _then(b.count.compareTo(a.count), a, b, _devFirst),
      _ => _devFirst,
    });
  }
  return (list: list, total: total);
}

int _devFirst(ProbeDev a, ProbeDev b) {
  var c = b.ssids.length.compareTo(a.ssids.length);
  if (c == 0) c = b.count.compareTo(a.count);
  if (c == 0) c = b.last.compareTo(a.last);
  return c != 0 ? c : a.mac.compareTo(b.mac);
}

/// The devices that asked for [r], the one that asked for it the most times first; a tie
/// goes to the one that asked for it last, then by MAC.
List<ProbeDev> askersOf(NetRank r) {
  final s = r.ssid;
  return List.of(r.devs)..sort((a, b) {
    var c = (b.ssids[s] ?? 0).compareTo(a.ssids[s] ?? 0);
    if (c == 0) c = (b.ssidLast[s] ?? 0).compareTo(a.ssidLast[s] ?? 0);
    return c != 0 ? c : a.mac.compareTo(b.mac);
  });
}

/// The names [d] asked for, with how many times, the most first; a tie goes to the one it
/// asked for last, then by name.
List<(String, int)> namesOf(ProbeDev d) => [for (final e in d.ssids.entries) (e.key, e.value)]
  ..sort((a, b) {
    var c = b.$2.compareTo(a.$2);
    if (c == 0) c = (d.ssidLast[b.$1] ?? 0).compareTo(d.ssidLast[a.$1] ?? 0);
    return c != 0 ? c : a.$1.compareTo(b.$1);
  });

/// What the devices asking for a network add up to: how many use a random address, the bands
/// they were heard on, and their makers (the registered ones), the most first.
class NetSummary {
  NetSummary(NetRank r) {
    final mk = <String, int>{};
    for (final d in r.devs) {
      bands |= d.bands;
      if (d.random) {
        random++;
        continue;
      }
      final v = Lookup.I.vendor(d.mac);
      if (v == null || v.isEmpty) continue;
      final m = shortMaker(v);
      mk[m] = (mk[m] ?? 0) + 1;
    }
    makers = [for (final e in mk.entries) (e.key, e.value)]..sort((a, b) => _then(b.$2.compareTo(a.$2), a, b, (x, y) => x.$1.compareTo(y.$1)));
  }
  int random = 0, bands = 0;
  late final List<(String, int)> makers;
}
