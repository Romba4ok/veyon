// Слой «Управление» поверх трансляции: ловит касания, ведёт жесты (TouchMapper) и показывает панель инструментов.
import 'dart:async';

import 'package:flutter/material.dart';

import 'control.dart';
import 'control_ui.dart';

class ControlLayer extends StatefulWidget {
  const ControlLayer({super.key, required this.session, required this.title, required this.videoSize, required this.onExit});
  final ControlSession session;
  final String title;
  final (int, int) Function() videoSize; // размер картинки в плеере: по нему считаются чёрные поля
  final VoidCallback onExit; // «Просмотр»
  @override
  State<ControlLayer> createState() => ControlLayerState();
}

class ControlLayerState extends State<ControlLayer> {
  late final TouchMapper mapper = TouchMapper(widget.session.add);
  final clock = Stopwatch()..start();
  Timer? _tick, _hide;
  bool panel = true; // при входе панель видна 5 с: так видно, где она живёт
  bool touchpad = false;
  CtlSection section = CtlSection.keys;
  Size _box = Size.zero;

  @override
  void initState() {
    super.initState();
    _tick = Timer.periodic(const Duration(milliseconds: 30), (_) => mapper.tick(clock.elapsedMilliseconds));
    _poke();
  }

  /// Все зажатые кнопки - отпустить (выход из режима, сворачивание). Вызывать до закрытия сеанса.
  void release() => mapper.cancel();

  @override
  void dispose() {
    _tick?.cancel();
    _hide?.cancel();
    mapper.cancel();
    super.dispose();
  }

  // панель прячется через 5 с после последнего касания; пока открыт ввод текста, остаётся
  void _poke() {
    _hide?.cancel();
    if (!panel) setState(() => panel = true);
    _hide = Timer(const Duration(seconds: 5), () {
      if (mounted && section != CtlSection.text) setState(() => panel = false);
    });
  }

  void _sync() {
    final (w, h) = widget.videoSize();
    mapper
      ..box = _box
      ..vw = w
      ..vh = h;
  }

  @override
  Widget build(BuildContext context) => LayoutBuilder(builder: (context, c) {
        _box = c.biggest;
        return Stack(children: [
          Positioned.fill(
            child: Listener(
              behavior: HitTestBehavior.opaque,
              onPointerDown: (e) {
                _sync();
                mapper.down(e.pointer, e.localPosition, clock.elapsedMilliseconds);
              },
              onPointerMove: (e) {
                _sync();
                mapper.move(e.pointer, e.localPosition, clock.elapsedMilliseconds);
              },
              onPointerUp: (e) => mapper.up(e.pointer, e.localPosition, clock.elapsedMilliseconds),
              onPointerCancel: (e) => mapper.up(e.pointer, e.localPosition, clock.elapsedMilliseconds),
              child: const SizedBox.expand(),
            ),
          ),
          Positioned(top: 0, left: 0, right: 0, child: ControlPill(visible: !panel, onTap: _poke)),
          Positioned(
            top: 0,
            left: 0,
            right: 0,
            child: Listener(
              onPointerDown: (_) => _poke(),
              child: ControlBar(
                visible: panel,
                title: widget.title,
                touchpad: touchpad,
                section: section,
                onTouchpad: (v) => setState(() {
                  touchpad = v;
                  mapper.mode = v ? PadMode.touchpad : PadMode.direct;
                }),
                onSection: (s) {
                  setState(() => section = s);
                  _poke();
                },
                onKey: (vk) => widget.session.addAll(keyEvents(vk)),
                onCombo: (k) => widget.session.add(combo(k)),
                onText: (prev, next) => widget.session.addAll(textEvents(prev, next)),
                onExit: widget.onExit,
              ),
            ),
          ),
        ]);
      });
}
