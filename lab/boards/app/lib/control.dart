// Управление ПК с доски (docs/PROTOCOL.md §7): координаты касаний, жесты -> события, пакеты событий, сеанс /ctl/*.
// Без виджетов: вся логика чистая и покрыта test/control_test.dart. Подпись запросов - в Kotlin (HostApi.request).
import 'dart:async';
import 'dart:convert';
import 'dart:math' as math;
import 'dart:ui';

import 'host.dart';

typedef Ev = Map<String, Object>;

// ---------- координаты ----------

/// Где внутри виджета [box] нарисована картинка [vw]x[vh] (BoxFit.contain: чёрные поля по бокам или сверху/снизу).
Rect videoRect(Size box, int vw, int vh) {
  if (vw <= 0 || vh <= 0 || box.isEmpty) return Rect.zero;
  final k = math.min(box.width / vw, box.height / vh);
  final w = vw * k, h = vh * k;
  return Rect.fromLTWH((box.width - w) / 2, (box.height - h) / 2, w, h);
}

/// Касание в координатах виджета -> 0..1 внутри картинки; null - касание на чёрном поле или размер видео ещё неизвестен.
Offset? toNorm(Offset p, Size box, int vw, int vh) {
  final r = videoRect(box, vw, vh);
  if (r.isEmpty || p.dx < r.left || p.dx > r.right || p.dy < r.top || p.dy > r.bottom) return null;
  return Offset((p.dx - r.left) / r.width, (p.dy - r.top) / r.height);
}

double _r5(double v) => (v.clamp(0.0, 1.0) * 1e5).round() / 1e5;

// ---------- жесты -> события ----------

enum PadMode { direct, touchpad }

class _Ptr {
  _Ptr(this.pos);
  Offset pos;
}

enum _Ph { idle, pending, drag, multi, done }

/// Превращает касания в события §7. Время - миллисекунды любых монотонных часов, одних и тех же для касаний и [tick].
/// Прямой режим: тап - клик, второй тап рядом и быстро - тот же клик в той же точке (Windows сама сложит двойной клик),
/// долгое нажатие - правая кнопка, перетаскивание - down/move/up, два пальца - прокрутка (тап двумя - правая кнопка).
/// Тачпад: палец двигает курсор относительно, тап - клик, «тап и сразу палец с движением» - перетаскивание.
class TouchMapper {
  TouchMapper(this.emit);
  final void Function(Ev) emit;

  static const slop = 12.0; // пикселей: меньше - ещё тап
  static const longMs = 500, doubleMs = 350, twoTapMs = 300;
  static const doubleDist = 40.0, padGain = 1.6, scrollK = 3.0, scrollStep = 24.0;

  Size box = Size.zero;
  int vw = 0, vh = 0;
  Offset cursor = const Offset(.5, .5); // где ПК держит курсор, по нашим событиям
  bool _known = false;
  PadMode _mode = PadMode.direct;
  final _ptrs = <int, _Ptr>{};
  _Ph _ph = _Ph.idle;
  Offset _first = Offset.zero;
  int _t0 = 0;
  bool _longDone = false, _tapDrag = false, _btnDown = false;
  Offset _lastN = const Offset(.5, .5);
  ({int ms, Offset pos, Offset? norm})? _lastTap;
  // два пальца
  Offset _c0 = Offset.zero, _cLast = Offset.zero;
  int _m0 = 0;
  bool _mMoved = false, _mBad = false;
  double _accX = 0, _accY = 0;

  PadMode get mode => _mode;
  set mode(PadMode m) {
    if (m == _mode) return;
    cancel();
    _mode = m;
    if (m == PadMode.touchpad && !_known) {
      _known = true;
      _put({'t': 'move'}, cursor); // курсор ПК неизвестен: ставим его в центр, дальше ведём сами
    }
  }

  Offset? _norm(Offset p) => toNorm(p, box, vw, vh);

  void _put(Ev e, Offset n) {
    cursor = n;
    _known = true;
    emit({...e, 'x': _r5(n.dx), 'y': _r5(n.dy)});
  }

  void _click(String b, Offset n) => _put({'t': 'click', 'b': b, 'n': 1}, n);

  Offset _centroid() {
    var s = Offset.zero;
    for (final p in _ptrs.values) {
      s += p.pos;
    }
    return s / _ptrs.length.toDouble();
  }

  void down(int id, Offset p, int ms) {
    _ptrs[id] = _Ptr(p);
    if (_ptrs.length == 1) {
      _ph = _Ph.pending;
      _first = p;
      _t0 = ms;
      _longDone = false;
      _tapDrag = _mode == PadMode.touchpad && _lastTap != null && ms - _lastTap!.ms <= doubleMs;
      if (_mode == PadMode.direct && _norm(p) == null) _ph = _Ph.done; // касание на чёрном поле не отправляем
    } else if (_ptrs.length == 2) {
      _endDrag();
      _ph = _Ph.multi;
      _m0 = ms;
      _mMoved = _mBad = false;
      _accX = _accY = 0;
      _c0 = _cLast = _centroid();
    }
  }

  void move(int id, Offset p, int ms) {
    final q = _ptrs[id];
    if (q == null) return;
    final d = p - q.pos;
    q.pos = p;
    switch (_ph) {
      case _Ph.pending:
        if (_ptrs.length != 1 || (p - _first).distance <= slop) return;
        _ph = _Ph.drag;
        if (_mode == PadMode.direct) {
          _lastN = _norm(_first) ?? cursor; // pending в прямом режиме - только если начало внутри картинки
          _put({'t': 'down', 'b': 'l'}, _lastN);
          _btnDown = true;
          _dragTo(p, p - _first);
        } else {
          if (_tapDrag) {
            _put({'t': 'down', 'b': 'l'}, cursor);
            _btnDown = true;
          }
          _dragTo(p, p - _first);
        }
      case _Ph.drag:
        _dragTo(p, d);
      case _Ph.multi:
        _twoFingers();
      case _Ph.idle || _Ph.done:
        break;
    }
  }

  void _dragTo(Offset p, Offset d) {
    if (_mode == PadMode.direct) {
      final n = _norm(p);
      if (n == null) return; // палец ушёл на чёрное поле: движения вне картинки не шлём
      _lastN = n;
      _put({'t': 'move'}, n);
    } else {
      final r = videoRect(box, vw, vh);
      if (r.isEmpty) return;
      _put({'t': 'move'}, Offset((cursor.dx + d.dx / r.width * padGain).clamp(0.0, 1.0), (cursor.dy + d.dy / r.height * padGain).clamp(0.0, 1.0)));
    }
  }

  void _twoFingers() {
    final c = _centroid();
    final d = c - _cLast;
    _cLast = c;
    if (!_mMoved) {
      if ((c - _c0).distance <= slop) return;
      _mMoved = true;
      if (_mode == PadMode.direct) {
        // колесо работает над курсором: сначала ставим его под пальцы
        final n = _norm(c);
        if (n == null) {
          _mBad = true;
        } else {
          _put({'t': 'move'}, n);
        }
      }
    }
    if (_mBad) return;
    // палец вниз - содержимое вниз - колесо «от себя» (+); палец вправо - вид уходит влево (-)
    _accY += d.dy * scrollK;
    _accX -= d.dx * scrollK;
    if (_accY.abs() >= scrollStep || _accX.abs() >= scrollStep) {
      final y = _accY.abs() >= scrollStep ? _accY.truncate() : 0, x = _accX.abs() >= scrollStep ? _accX.truncate() : 0;
      _accY -= y;
      _accX -= x;
      emit({'t': 'scroll', 'dy': y, 'dx': x});
    }
  }

  void up(int id, Offset p, int ms) {
    if (_ptrs.remove(id) == null) return;
    switch (_ph) {
      case _Ph.pending:
        _tap(ms);
        _ph = _Ph.idle;
      case _Ph.drag:
        _endDrag();
        _ph = _Ph.idle;
      case _Ph.multi:
        if (!_mMoved && ms - _m0 < twoTapMs) {
          final n = _mode == PadMode.direct ? _norm(_c0) : cursor;
          if (n != null) _click('r', n);
        }
        _ph = _Ph.done; // оставшийся палец ничего не делает, пока не поднимут все
      case _Ph.idle || _Ph.done:
        break;
    }
    if (_ptrs.isEmpty) _ph = _Ph.idle;
  }

  void _endDrag() {
    if (!_btnDown) return;
    _btnDown = false;
    _lastTap = null;
    _put({'t': 'up', 'b': 'l'}, _mode == PadMode.direct ? _lastN : cursor);
  }

  void _tap(int ms) {
    if (_longDone) return;
    if (_mode == PadMode.touchpad) {
      _lastTap = (ms: ms, pos: _first, norm: null);
      _click('l', cursor);
      return;
    }
    var n = _norm(_first);
    final lt = _lastTap;
    if (lt != null && lt.norm != null && ms - lt.ms <= doubleMs && (_first - lt.pos).distance <= doubleDist) {
      n = lt.norm; // дрожание пальца не должно выбить второй клик из зоны двойного клика Windows
      _lastTap = null;
    } else {
      _lastTap = (ms: ms, pos: _first, norm: n);
    }
    if (n != null) _click('l', n);
  }

  /// Вызывать каждые ~30 мс: долгое нажатие без движения - правая кнопка.
  void tick(int ms) {
    if (_ph != _Ph.pending || _longDone || _ptrs.length != 1 || ms - _t0 < longMs) return;
    _longDone = true;
    _lastTap = null;
    final n = _mode == PadMode.direct ? _norm(_first) : cursor;
    if (n != null) _click('r', n);
  }

  /// Сворачивание, смена режима, выход: всё зажатое отпускаем.
  void cancel() {
    _endDrag();
    _ptrs.clear();
    _ph = _Ph.idle;
    _lastTap = null;
  }
}

// ---------- клавиатура ----------

/// Нажать и отпустить клавишу (имена - белый список ПК: ESC, ENTER, TAB, BACK, LEFT, F5, A...).
List<Ev> keyEvents(String vk) => [
      {'t': 'key', 'vk': vk, 'down': true},
      {'t': 'key', 'vk': vk, 'down': false},
    ];

Ev combo(List<String> keys) => {'t': 'combo', 'keys': keys};

/// Правка поля ввода -> события: дописанное уходит текстом (по ≤200 символов), удалённое - нажатиями Backspace.
List<Ev> textEvents(String prev, String next) {
  final a = prev.runes.toList(), b = next.runes.toList();
  var i = 0;
  while (i < a.length && i < b.length && a[i] == b[i]) {
    i++;
  }
  final out = <Ev>[];
  for (var k = 0; k < math.min(a.length - i, 100); k++) {
    out.addAll(keyEvents('BACK'));
  }
  final add = String.fromCharCodes(b.skip(i));
  var s = 0;
  while (s < add.length) {
    var e = math.min(s + 200, add.length);
    if (e < add.length && add.codeUnitAt(e - 1) >= 0xD800 && add.codeUnitAt(e - 1) < 0xDC00) e--; // не режем суррогатную пару
    out.add({'t': 'text', 's': add.substring(s, e)});
    s = e;
  }
  return out;
}

// ---------- пакеты событий ----------

/// Очередь событий до отправки: подряд идущие move и scroll сливаются, hb не дублируется.
class EventBatch {
  final _q = <Ev>[];
  bool get isEmpty => _q.isEmpty;
  int get length => _q.length;

  void add(Ev e) {
    final l = _q.isEmpty ? null : _q.last;
    if (l != null) {
      final t = e['t'];
      if (t == l['t'] && t == 'move') {
        _q[_q.length - 1] = e;
        return;
      }
      if (t == l['t'] && t == 'hb') return;
      if (t == l['t'] && t == 'scroll') {
        _q[_q.length - 1] = {'t': 'scroll', 'dy': (l['dy'] as int) + (e['dy'] as int), 'dx': (l['dx'] as int) + (e['dx'] as int)};
        return;
      }
    }
    _q.add(e);
  }

  List<Ev> take([int max = 200]) {
    final n = math.min(max, _q.length);
    final r = _q.sublist(0, n);
    _q.removeRange(0, n);
    return r;
  }
}

// ---------- ошибки ----------

/// Почему управление не началось или оборвалось. code: busy, perm, net, revoked, unverified, blocked, expired, sig, lost, unavail, source, limit, other.
class CtlFailure {
  const CtlFailure(this.code, this.text);
  final String code;
  final String text;
}

/// Ответ HostApi.request -> null, если всё хорошо; иначе понятная причина (docs/PROTOCOL.md §2, §6).
CtlFailure? ctlFailure(Map<String, dynamic> r) {
  final st = (r['status'] as num?)?.toInt() ?? 0;
  final body = '${r['body'] ?? ''}'.trim();
  if (r['unverified'] == true) {
    return const CtlFailure('unverified', 'ПК не подтвердил подлинность. Возможна подмена, обратитесь к администратору.');
  }
  if (r['revoked'] == true) {
    return const CtlFailure('revoked', 'Компьютер удалил привязку этой доски. Добавьте компьютер заново.');
  }
  if (st >= 200 && st < 300) return null;
  if (st == 0) return const CtlFailure('net', 'Нет связи с компьютером. Управление остановлено.');
  if (st == 409) {
    return body.contains('busy')
        ? const CtlFailure('busy', 'Компьютером уже управляет другая доска. Попробуйте позже.')
        : const CtlFailure('lost', 'Компьютер закрыл сеанс управления.');
  }
  if (st == 403) {
    if (body.startsWith('no permission')) {
      return const CtlFailure('perm', 'Компьютер не разрешает этой доске управление. Включите право «Управление» в окне CaspianScreen на компьютере.');
    }
    if (body.startsWith('blocked')) return const CtlFailure('blocked', 'Доска заблокирована администратором компьютера.');
    if (body.startsWith('expired')) return const CtlFailure('expired', 'Срок доступа этой доски к компьютеру истёк.');
    return CtlFailure('sig', 'Компьютер не принял запрос. Проверьте, что время на доске и компьютере совпадает. Ответ: $body');
  }
  if (st == 429) return const CtlFailure('limit', 'Слишком много запросов к компьютеру. Подождите немного.');
  if (st == 501) return const CtlFailure('unavail', 'На компьютере управление недоступно: программа запущена без модуля ввода.');
  if (st == 400 && body.contains('bad source')) {
    return const CtlFailure('source', 'Компьютер не смог определить транслируемую область. Проверьте источник трансляции.');
  }
  return CtlFailure('other', 'Компьютер ответил неожиданно ($st). Обновите CaspianScreen на компьютере и приложение на доске.');
}

// ---------- сеанс ----------

typedef Sender = Future<Map<String, dynamic>> Function(String id, String method, String path, {Map<String, String> params, String? bodyJson});

String _newSession() {
  final r = math.Random.secure();
  return List.generate(16, (_) => r.nextInt(16).toRadixString(16)).join();
}

/// Сеанс управления на одном ПК: /ctl/open, пакеты /ctl/events каждые [flushEvery] (один запрос за раз), hb каждые [hbEvery], /ctl/close.
/// Если сеанс оборвался сам (ПК закрыл, права сняты, сеть пропала), вызывается [onEnd] - один раз.
class ControlSession {
  ControlSession(this.hostId, {Sender? send, this.onEnd, this.flushEvery = const Duration(milliseconds: 70), this.hbEvery = const Duration(seconds: 2)})
      : _send = send ?? HostApi.request,
        id = _newSession();
  final String hostId, id;
  final void Function(CtlFailure)? onEnd;
  (int, int)? source; // размер транслируемой области по ответу ПК: запасной размер картинки для касаний
  final Duration flushEvery, hbEvery;
  final Sender _send;
  final _batch = EventBatch();
  bool _open = false, _busy = false;
  int _fails = 0;
  Timer? _flush, _hb;

  bool get isOpen => _open;

  Future<CtlFailure?> open() async {
    final r = await _send(hostId, 'POST', '/ctl/open', bodyJson: jsonEncode({'session': id, 'mode': 'direct'}));
    final f = ctlFailure(r);
    if (f != null) return f;
    try {
      final s = (jsonDecode('${r['body']}') as Map)['source'];
      final w = (s['w'] as num).toInt(), h = (s['h'] as num).toInt();
      if (w > 0 && h > 0) source = (w, h);
    } catch (_) {} // старый ПК не присылает размер
    _open = true;
    _flush = Timer.periodic(flushEvery, (_) => _pump());
    _hb = Timer.periodic(hbEvery, (_) => add({'t': 'hb'}));
    return null;
  }

  void add(Ev e) {
    if (_open) _batch.add(e);
  }

  void addAll(Iterable<Ev> l) => l.forEach(add);

  Future<CtlFailure?> _post(List<Ev> evs) async => ctlFailure(await _send(hostId, 'POST', '/ctl/events', bodyJson: jsonEncode({'session': id, 'events': evs})));

  Future<void> _pump() async {
    if (_busy || !_open || _batch.isEmpty) return;
    _busy = true;
    final f = await _post(_batch.take());
    _busy = false;
    if (f == null) {
      _fails = 0;
    } else if (f.code == 'limit' || (f.code == 'net' && ++_fails < 3)) {
      // потерянная пачка не страшна: ПК сам отпустит кнопки по таймауту
    } else {
      _stop();
      onEnd?.call(f);
    }
  }

  void _stop() {
    _open = false;
    _flush?.cancel();
    _hb?.cancel();
  }

  /// Выход из режима: остаток событий (отпускание кнопок) и /ctl/close. Ошибки не важны: ПК закроет сеанс сам по таймауту.
  Future<void> close() async {
    if (!_open) return;
    _stop();
    final rest = _batch.take();
    if (rest.isNotEmpty) await _post(rest);
    await _send(hostId, 'POST', '/ctl/close', bodyJson: jsonEncode({'session': id}));
  }
}
