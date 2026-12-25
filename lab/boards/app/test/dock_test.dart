// Поведение панели управления у края: режимы, меню «Ввод», края и запоминание, сворачивание, пульт слайдов.
// Главное: касания панели, меню и ручки не уходят на ПК, а касания рабочего стола уходят как прежде.
import 'dart:convert';

import 'package:board_viewer/control.dart';
import 'package:board_viewer/control_layer.dart';
import 'package:board_viewer/control_ui.dart';
import 'package:board_viewer/ui.dart';
import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:shared_preferences/shared_preferences.dart';

const sizes = {'phone-land': Size(800, 360), 'phone': Size(412, 915), 'board': Size(1920, 1080)};

void main() {
  late List<Map> sent; // события, ушедшие на ПК (кроме hb)
  late ControlSession session;
  final key = GlobalKey<ControlLayerState>();

  Future<Map<String, dynamic>> send(String id, String method, String path, {Map<String, String> params = const {}, String? bodyJson}) async {
    if (path == '/ctl/events') {
      for (final e in (jsonDecode(bodyJson!)['events'] as List).cast<Map>()) {
        if (e['t'] != 'hb') sent.add(e);
      }
    }
    return {'status': 200, 'body': '{"ok":true}'};
  }

  var changed = 0;

  Future<void> start(WidgetTester t, Size size, {Map<String, Object> prefs = const {}}) async {
    SharedPreferences.setMockInitialValues(prefs);
    t.view.physicalSize = size;
    t.view.devicePixelRatio = 1;
    addTearDown(t.view.reset);
    sent = [];
    session = ControlSession('h', send: send, flushEvery: const Duration(milliseconds: 10), hbEvery: const Duration(hours: 1));
    await session.open();
    await t.pumpWidget(MaterialApp(
      theme: caspianTheme(),
      builder: adaptiveScale,
      home: Scaffold(
        resizeToAvoidBottomInset: false,
        body: ControlLayer(
          key: key,
          session: session,
          title: 'Кабинет 605',
          videoSize: () => (1920, 1080),
          onExit: () {},
          quality: '1280×720 · 30 к/с',
          onChangeHost: () => changed++,
        ),
      ),
    ));
    await t.pump(const Duration(milliseconds: 50));
  }

  Future<void> settle(WidgetTester t) async {
    for (var i = 0; i < 10; i++) {
      await t.pump(const Duration(milliseconds: 60));
    }
  }

  Future<void> finish(WidgetTester t) async {
    await session.close();
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(milliseconds: 50));
  }

  /// Точка на картинке рабочего стола вдали от панели.
  Offset desk(WidgetTester t) {
    final s = t.view.physicalSize;
    return Offset(s.width / 2, s.height > s.width ? s.height / 2 : s.height * 0.2); // на портретном экране картинка ПК - полоса посередине
  }

  List<String> kinds() => sent.map((e) => '${e['t']}').toList();

  for (final MapEntry(key: name, value: size) in sizes.entries) {
    testWidgets('modes and touch areas $name', (t) async {
      await start(t, size);
      expect(find.byKey(const Key('dock-bar')), findsOneWidget);
      expect(key.currentState!.edge, DockEdge.bottom);
      // кнопки панели и ручка: не меньше 36 точек и не крупнее 4,5% короткой стороны экрана (общее увеличение доски снято)
      final short = t.view.physicalSize.shortestSide;
      for (final k in ['dock-handle', 'mode-touch', 'mode-pad', 'dock-input', 'dock-slides', 'dock-collapse']) {
        final r = t.getRect(find.byKey(Key(k)));
        expect(r.width >= 35.9 && r.height >= 35.9 && r.height <= (short * 0.045).clamp(36.0, 56.0) + 0.1, isTrue, reason: '$k: $r');
      }
      await t.tap(find.byKey(const Key('mode-pad')));
      await settle(t);
      expect(key.currentState!.mapper.mode, PadMode.touchpad);
      await t.tap(find.byKey(const Key('mode-touch')));
      await settle(t);
      expect(key.currentState!.mapper.mode, PadMode.direct);
      // смена режима сама ставит курсор в центр (так было и раньше); щелчков и нажатий от кнопок нет
      expect(kinds().where((k) => k != 'move'), isEmpty, reason: 'касания кнопок не уходят на ПК');
      // касание рабочего стола работает как прежде
      await t.tapAt(desk(t));
      await settle(t);
      expect(kinds(), contains('click'));
      await finish(t);
    });

    testWidgets('input menu opens, closes, outside tap is not sent $name', (t) async {
      await start(t, size);
      await t.tap(find.byKey(const Key('dock-input')));
      await settle(t);
      expect(find.byKey(const Key('menu-keys')), findsOneWidget);
      expect(find.byKey(const Key('menu-combos')), findsOneWidget);
      expect(find.byKey(const Key('menu-text')), findsOneWidget);
      await t.tap(find.byKey(const Key('dock-input'))); // повторное нажатие закрывает
      await settle(t);
      expect(find.byKey(const Key('dock-menu')), findsNothing);

      await t.tap(find.byKey(const Key('dock-input')));
      await settle(t);
      await t.tap(find.byKey(const Key('menu-keys')));
      await settle(t);
      await t.tap(find.text('Esc'));
      await settle(t);
      expect(sent.where((e) => e['t'] == 'key').map((e) => e['vk']).toSet(), {'ESC'});
      await t.tap(find.byKey(const Key('menu-back')));
      await settle(t);
      await t.tap(find.byKey(const Key('menu-combos')));
      await settle(t);
      await t.tap(find.text('Ctrl+C'));
      await settle(t);
      expect(kinds(), contains('combo'));

      sent.clear();
      await t.tapAt(desk(t)); // касание мимо меню закрывает его и не щёлкает на ПК
      await settle(t);
      expect(find.byKey(const Key('dock-menu')), findsNothing);
      expect(sent, isEmpty);

      await t.tap(find.byKey(const Key('dock-input')));
      await settle(t);
      await t.tap(find.byKey(const Key('menu-text')));
      await settle(t);
      await t.enterText(find.byType(TextField), 'ab');
      await settle(t);
      expect(sent.where((e) => e['t'] == 'text').map((e) => e['s']).join(), 'ab');
      await finish(t);
    });

    testWidgets('dock to both sides, remembered $name', (t) async {
      await start(t, size);
      final h = t.view.physicalSize.height, w = t.view.physicalSize.width;
      final handle = t.getCenter(find.byKey(const Key('dock-handle')));
      final g = await t.startGesture(handle);
      for (var i = 1; i <= 10; i++) {
        await g.moveTo(Offset.lerp(handle, Offset(8, h / 2), i / 10)!);
        await t.pump(const Duration(milliseconds: 16));
      }
      await g.up();
      await settle(t);
      expect(key.currentState!.edge, DockEdge.left);
      expect(sent, isEmpty, reason: 'перетаскивание ручки не уходит на ПК');
      expect((await SharedPreferences.getInstance()).getString(edgePref), 'left');
      // меню у бокового края раскрывается к центру
      await t.tap(find.byKey(const Key('dock-input')));
      await settle(t);
      final bar = t.getRect(find.byKey(const Key('dock-bar'))), menu = t.getRect(find.byKey(const Key('dock-menu')));
      expect(menu.left >= bar.right, isTrue);
      await t.tap(find.byKey(const Key('dock-input')));
      await settle(t);

      await t.drag(find.byKey(const Key('dock-handle')), Offset(w - 8 - t.getCenter(find.byKey(const Key('dock-handle'))).dx, 0));
      await settle(t);
      expect(key.currentState!.edge, DockEdge.right);
      await t.tap(find.byKey(const Key('dock-input')));
      await settle(t);
      expect(t.getRect(find.byKey(const Key('dock-menu'))).right <= t.getRect(find.byKey(const Key('dock-bar'))).left, isTrue);
      // обычное нажатие кнопки панель не двигает
      await t.tap(find.byKey(const Key('dock-input')));
      await t.tap(find.byKey(const Key('mode-pad')));
      await settle(t);
      expect(key.currentState!.edge, DockEdge.right);
      await finish(t);

      // после перезапуска - тот же край
      await start(t, size, prefs: {edgePref: 'right'});
      expect(key.currentState!.edge, DockEdge.right);
      await finish(t);
    });

    testWidgets('connection info: quality and change PC $name', (t) async {
      for (final edge in ['bottom', 'left']) {
        await start(t, size, prefs: {edgePref: edge});
        changed = 0;
        await t.tap(find.byKey(const Key('dock-info')));
        await settle(t);
        expect(find.byKey(const Key('info-quality')), findsOneWidget);
        expect(find.textContaining('1280×720 · 30 к/с'), findsWidgets);
        await t.tap(find.byKey(const Key('info-change')));
        await settle(t);
        expect(changed, 1);
        expect(sent, isEmpty);
        await finish(t);
      }
    });

    testWidgets('collapse to tab and back $name', (t) async {
      await start(t, size, prefs: {edgePref: 'left'});
      await t.tap(find.byKey(const Key('dock-collapse')));
      await settle(t);
      expect(find.byKey(const Key('dock-bar')), findsNothing);
      final tab = t.getRect(find.byKey(const Key('dock-tab')));
      expect(tab.left, lessThan(1)); // язычок у выбранного края
      await t.tap(find.byKey(const Key('dock-tab')));
      await settle(t);
      expect(find.byKey(const Key('dock-bar')), findsOneWidget);
      expect(sent, isEmpty);
      await finish(t);
    });

    testWidgets('slides remote and return to the chosen edge $name', (t) async {
      await start(t, size, prefs: {edgePref: 'right'});
      await t.tap(find.byKey(const Key('dock-slides')));
      await settle(t);
      expect(find.byKey(const Key('dock-bar')), findsNothing);
      final next = t.getRect(find.byKey(const Key('slide-next')));
      expect(next.width, greaterThan(t.getRect(find.byKey(const Key('slide-prev'))).width));
      expect(next.width, greaterThan(t.getRect(find.byKey(const Key('slide-exit'))).width));
      await t.tap(find.byKey(const Key('slide-next')));
      await settle(t);
      await t.tap(find.byKey(const Key('slide-next')));
      await settle(t);
      expect(t.getRect(find.byKey(const Key('slide-next'))), next, reason: '«Дальше» остаётся на месте');
      await t.tap(find.byKey(const Key('slide-prev')));
      await settle(t);
      expect(sent.where((e) => e['t'] == 'key' && e['down'] == true).map((e) => e['vk']).toList(), ['RIGHT', 'RIGHT', 'LEFT']);
      expect(kinds().toSet(), {'key'});
      await t.tap(find.byKey(const Key('slide-exit')));
      await settle(t);
      expect(find.byKey(const Key('slides-remote')), findsNothing);
      expect(find.byKey(const Key('dock-bar')), findsOneWidget);
      expect(key.currentState!.edge, DockEdge.right);
      await finish(t);
    });
  }
}
