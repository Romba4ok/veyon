// Слой «Управление» поверх трансляции: ловит касания, ведёт жесты (TouchMapper) и показывает панель у края (ControlDock).
// Касания панели, меню и ручки забирает панель (она выше в стеке), до TouchMapper доходят только касания рабочего стола.
import 'dart:async';

import 'package:flutter/material.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'control.dart';
import 'control_ui.dart';

class ControlLayer extends StatefulWidget {
  const ControlLayer({super.key, required this.session, required this.title, required this.videoSize, required this.onExit, this.quality = '', this.onChangeHost});
  final ControlSession session;
  final String title;
  final String quality; // «1280×720 · 30 к/с»: показывается в сведениях о подключении
  final VoidCallback? onChangeHost; // «Сменить компьютер»
  final (int, int) Function() videoSize; // размер картинки в плеере: по нему считаются чёрные поля
  final VoidCallback onExit;
  @override
  State<ControlLayer> createState() => ControlLayerState();
}

const edgePref = 'ctl_edge';

class ControlLayerState extends State<ControlLayer> {
  late final TouchMapper mapper = TouchMapper(widget.session.add);
  final clock = Stopwatch()..start();
  Timer? _tick;
  DockEdge edge = DockEdge.bottom; // край выбирает пользователь, ручкой; запоминается
  bool touchpad = false, slides = false, collapsed = false;
  CtlMenu? menu;
  SharedPreferences? _prefs;
  Size _box = Size.zero;

  @override
  void initState() {
    super.initState();
    _tick = Timer.periodic(const Duration(milliseconds: 30), (_) => mapper.tick(clock.elapsedMilliseconds));
    SharedPreferences.getInstance().then((p) {
      _prefs = p;
      if (mounted) setState(() => edge = dockEdgeFrom(p.getString(edgePref)));
    });
  }

  /// Все зажатые кнопки - отпустить (выход из режима, сворачивание). Вызывать до закрытия сеанса.
  void release() => mapper.cancel();

  @override
  void dispose() {
    _tick?.cancel();
    mapper.cancel();
    super.dispose();
  }

  void _sync() {
    final (w, h) = widget.videoSize();
    mapper
      ..box = _box
      ..vw = w
      ..vh = h;
  }

  void _key(String vk) => widget.session.addAll(keyEvents(vk));

  @override
  Widget build(BuildContext context) => LayoutBuilder(builder: (context, c) {
        _box = c.biggest;
        return Stack(children: [
          Positioned.fill(
            child: Listener(
              key: const Key('desk'),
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
          Positioned.fill(
            child: ControlDock(
              title: widget.title,
              quality: widget.quality,
              onChangeHost: widget.onChangeHost,
              edge: edge,
              touchpad: touchpad,
              menu: menu,
              slides: slides,
              collapsed: collapsed,
              onEdge: (e) {
                setState(() => edge = e);
                _prefs?.setString(edgePref, e.name);
              },
              onTouchpad: (v) => setState(() {
                touchpad = v;
                mapper.mode = v ? PadMode.touchpad : PadMode.direct;
              }),
              onMenu: (m) => setState(() => menu = m),
              onSlides: (v) => setState(() {
                slides = v;
                menu = null;
                collapsed = false; // после пульта панель возвращается на свой край развёрнутой
              }),
              onCollapsed: (v) => setState(() {
                collapsed = v;
                menu = null;
              }),
              onKey: _key,
              onCombo: (k) => widget.session.add(combo(k)),
              onText: (prev, next) => widget.session.addAll(textEvents(prev, next)),
            ),
          ),
        ]);
      });
}
