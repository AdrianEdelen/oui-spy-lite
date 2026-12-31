// Pages that stay built while out of sight hold still there. The tabs' IndexedStack keeps all
// five pages built, and a page under another one pushed over it stays built too; each listens
// to the feed, which changes several times a second on a busy mesh. A hidden page rebuilding
// at that rate kept the phone busy with work nobody sees, and a tap waited behind it. So a
// hidden page skips its rebuilds. Coming back on view rebuilds it once (Visibility and
// TickerMode are dependencies), with everything that changed meanwhile.
import 'dart:async';

import 'package:flutter/widgets.dart';

/// Whether [context] is on view: its tab is the one shown (an IndexedStack's Visibility) and
/// no page is pushed over it (the Navigator turns a covered route's tickers off). A dependency:
/// the widget is built again when this changes.
bool pageShown(BuildContext context) => Visibility.of(context) && TickerMode.valuesOf(context).enabled;

/// A [ListenableBuilder] that rebuilds on [listenable] only while on view ([pageShown]).
/// Hidden, the changes are skipped; shown again, it builds once with the current state.
/// With [every], the changes within it are drawn together, at most once each [every] (a
/// long list that a busy feed changes many times a second, as the Feed's).
class ShownBuilder extends StatefulWidget {
  const ShownBuilder({super.key, required this.listenable, required this.builder, this.child, this.every});
  final Listenable listenable;
  final TransitionBuilder builder;
  final Widget? child;
  final Duration? every;

  @override
  State<ShownBuilder> createState() => _ShownBuilderState();
}

class _ShownBuilderState extends State<ShownBuilder> {
  bool _shown = true;
  Timer? _due;

  @override
  void initState() {
    super.initState();
    widget.listenable.addListener(_changed);
  }

  @override
  void didUpdateWidget(ShownBuilder old) {
    super.didUpdateWidget(old);
    if (old.listenable != widget.listenable) {
      old.listenable.removeListener(_changed);
      widget.listenable.addListener(_changed);
    }
  }

  @override
  void dispose() {
    widget.listenable.removeListener(_changed);
    _due?.cancel();
    super.dispose();
  }

  void _changed() {
    if (!_shown || !mounted) return;
    final every = widget.every;
    if (every == null) {
      setState(() {});
    } else {
      _due ??= Timer(every, () {
        _due = null;
        if (_shown && mounted) setState(() {});
      });
    }
  }

  @override
  Widget build(BuildContext context) {
    _shown = pageShown(context);
    return widget.builder(context, widget.child);
  }
}

/// A [ListenableBuilder] that rebuilds only when [select] gives a different value: a strip
/// that shows two or three things from a model that changes all the time.
class SelectBuilder<T> extends StatefulWidget {
  const SelectBuilder({super.key, required this.listenable, required this.select, required this.builder});
  final Listenable listenable;
  final T Function() select;
  final WidgetBuilder builder;

  @override
  State<SelectBuilder<T>> createState() => _SelectBuilderState<T>();
}

class _SelectBuilderState<T> extends State<SelectBuilder<T>> {
  late T _last;

  @override
  void initState() {
    super.initState();
    _last = widget.select();
    widget.listenable.addListener(_changed);
  }

  @override
  void didUpdateWidget(SelectBuilder<T> old) {
    super.didUpdateWidget(old);
    if (old.listenable != widget.listenable) {
      old.listenable.removeListener(_changed);
      widget.listenable.addListener(_changed);
    }
  }

  @override
  void dispose() {
    widget.listenable.removeListener(_changed);
    super.dispose();
  }

  void _changed() {
    final v = widget.select();
    if (v != _last && mounted) setState(() => _last = v);
  }

  @override
  Widget build(BuildContext context) {
    _last = widget.select();
    return widget.builder(context);
  }
}
