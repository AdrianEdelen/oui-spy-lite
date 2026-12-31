// OUI-APEX v92 by Luke Switzer. See assets/apex-LICENSE.txt.
// Keep large, Wi-Fi-only vendor sets indexed on the phone. A node's OUI
// filter would also match Bluetooth and can hold only a limited list.
class Apex {
  static final Map<String, String> _byPrefix = {};
  static final Map<String, String> _search = {};

  static void load(Map data) {
    _byPrefix.clear();
    _search.clear();
    (data['wifi'] as Map).forEach((key, values) {
      for (final id in values as List) {
        _byPrefix[id as String] = key as String;
      }
      _search[key as String] = values.join(' ');
    });
  }

  static bool hasPrefix(String key, String query) {
    final q = query.replaceAll(RegExp('[:-]'), '').toUpperCase();
    return q.length >= 3 && (_search[key]?.contains(q) ?? false);
  }

  static bool wifiHit(String key, String hex) =>
      hex.length >= 6 && _byPrefix[hex.substring(0, 6)] == key;

  static RegExp pattern(String type, String value) {
    if (type.endsWith('-GLOB')) {
      final body = value
          .split('')
          .map(
            (c) => c == '*'
                ? '.*'
                : c == '?'
                ? '.'
                : RegExp.escape(c),
          )
          .join();
      return RegExp('^$body\$', caseSensitive: false);
    }
    // A letter-to-digit transition is a boundary in OUI-APEX.
    String edge(String c) => RegExp('[0-9]').hasMatch(c)
        ? '[0-9]'
        : RegExp('[a-zA-Z\\x80-\\uffff]').hasMatch(c)
        ? '[a-zA-Z\\x80-\\uffff]'
        : '';
    final left = edge(value[0]), right = edge(value[value.length - 1]);
    return RegExp(
      (left.isEmpty ? '' : '(?<!$left)') +
          RegExp.escape(value) +
          (right.isEmpty ? '' : '(?!$right)'),
      caseSensitive: false,
    );
  }
}
