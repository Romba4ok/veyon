import 'dart:async';
import 'dart:io';

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:media_kit/media_kit.dart';
import 'package:media_kit_video/media_kit_video.dart';

import 'native_video.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'control.dart';
import 'control_layer.dart';
import 'control_ui.dart';
import 'host.dart';
import 'setup.dart';
import 'ui.dart';

/// IP этого устройства в локальной сети: его вводит админ в окне программы на ПК.
/// Адрес мобильного интернета (rmnet, ccmni...) админу бесполезен: с ПК в локальной сети по нему не достучаться.
Future<String?> ownIp() async {
  try {
    final l = (await NetworkInterface.list(type: InternetAddressType.IPv4))
        .where((i) => !RegExp(r'^(rmnet|ccmni|pdp|clat|v4-|dummy|tun|ppp|lo)').hasMatch(i.name))
        .toList();
    // Wi-Fi, раздача (swlan, ap, softap) и Ethernet - первыми
    int rank(NetworkInterface i) => RegExp(r'^(wlan|swlan|ap|softap|eth)').hasMatch(i.name) ? 0 : 1;
    l.sort((a, b) => rank(a) - rank(b));
    for (final i in l) {
      for (final a in i.addresses) {
        if (!a.isLoopback && !a.address.startsWith('169.254.')) return a.address;
      }
    }
  } catch (_) {}
  return null;
}

void main() async {
  WidgetsFlutterBinding.ensureInitialized();
  MediaKit.ensureInitialized();
  SystemChrome.setEnabledSystemUIMode(SystemUiMode.immersiveSticky);
  final prefs = await SharedPreferences.getInstance();
  runApp(MaterialApp(
    debugShowCheckedModeBanner: false,
    title: 'CaspianScreen',
    theme: caspianTheme(),
    builder: adaptiveScale, // доска и 4K: тот же интерфейс крупнее, а не растянутый телефонный
    home: Home(prefs),
  ));
}

class Home extends StatefulWidget {
  const Home(this.prefs, {super.key});
  final SharedPreferences prefs;
  @override
  State<Home> createState() => _HomeState();
}

class _HomeState extends State<Home> with WidgetsBindingObserver {
  final player = Player();
  late final nv = NativeVideo(onEvent: _onNative);
  bool native = false; // играет NativeVideo (поток /stream2), а не mpv
  int nw = 0, nh = 0; // размер картинки у NativeVideo
  Map<String, dynamic> nstats = const {};
  String quality = ''; // «1280×720 · 30 к/с» для панели управления
  int nativeFails = 0; // NativeVideo оборвался, не показав ни кадра: после двух раз этот ПК играет через mpv
  late final controller = VideoController(player);
  List<HostBinding> hosts = []; // привязанные ПК (хранит Kotlin, HostLink)
  Map<String, SeenHost> seen = {}; // из них ответившие на поиск прямо сейчас
  final infoAt = <String, DateTime>{}; // когда права ПК в списке обновлялись в последний раз
  String? hostId; // ПК, который показываем
  String? addr; // его последний известный "ip:порт"
  bool control = false; // режим «Управление»: сеанс /ctl открыт, поверх трансляции слой касаний
  bool wantControl = false; // «Управление» нажато в списке: включаем, как только пойдёт картинка
  bool starting = false; // сеанс управления открывается
  ControlSession? ctl;
  final layerKey = GlobalKey<ControlLayerState>();
  String? toast; // короткое сообщение вверху экрана (причина отказа управления)
  Timer? toastTimer;
  bool picking = true; // показан главный экран со списком ПК
  (String, String)? notice; // пояснение на весь экран: отзыв привязки, отказ ПК
  bool hasVideo = false;
  double speed = 1; // чуть больше 1, пока догоняем эфир
  double? buffered; // секунд видео в запасе у плеера
  bool busy = false;
  bool scanning = false;
  bool bar = false; // верхняя панель с кнопкой "Сменить ПК"
  String status = ''; // что происходит при подключении: только по реальным событиям поиска и плеера
  String detail = ''; // пояснение к нему мелким шрифтом
  bool lost = false; // подключение сорвалось или поток оборвался: ждём, пока ПК станет доступен
  String stats = ''; // диагностика под названием ПК, пока видна панель
  String? myIp; // IP этого устройства, для подключения админом
  Timer? retry, barTimer;
  DateTime lastOpen = DateTime.fromMillisecondsSinceEpoch(0);
  DateTime? lastPos; // когда плеер в последний раз сдвинул время: нет движения - картинка встала
  bool away = false; // приложение свёрнуто
  bool casting = false; // показываем ПК по команде (админа или самого ПК), а не выбранный на устройстве
  String? message; // сообщение админа на весь экран
  Timer? msgTimer;

  HostBinding? _byId(String? id) => hosts.where((h) => h.id == id).firstOrNull;
  /// компьютер кабинета (окно «Ключ администратора»): задан - доска показывает и принимает только его
  String get room => widget.prefs.getString(roomHostKey) ?? '';
  bool _inRoom(HostBinding h) => isRoomHost(room, name: seen[h.id]?.name ?? h.name, addr: seen[h.id]?.addr ?? h.addr) ||
      isRoomHost(room, name: h.name, addr: h.addr);
  String? get name => _byId(hostId)?.name;

  // Свёрнутое приложение теряет поверхность видео, и после возврата картинка замирает: закрываем поток и открываем заново
  @override
  void didChangeAppLifecycleState(AppLifecycleState s) {
    if (s == AppLifecycleState.resumed) {
      if (!away) return;
      away = false;
      if (!picking) {
        setState(() => status = 'Подключаемся к компьютеру');
        _connect();
      }
    } else if (s == AppLifecycleState.paused || s == AppLifecycleState.hidden) {
      if (away) return;
      away = true;
      retry?.cancel();
      _stopControl(why: 'Управление остановлено: приложение было свёрнуто');
      if (!picking) _stopVideo(); // ПК перестаёт кодировать, пока приложение не на экране
    }
  }

  // «Настройка доски» (lib/setup.dart): при запуске, пока не включены разрешения; «Позже» - до следующего запуска
  bool setupOpen = false, setupLater = false;
  Future<void> _setup() async {
    if (setupOpen || setupLater || !mounted) return;
    setupOpen = true;
    final shown = await showSetupIfNeeded(context);
    setupOpen = false;
    if (shown) setupLater = true;
  }

  @override
  void initState() {
    super.initState();
    WidgetsBinding.instance.addObserver(this);
    WidgetsBinding.instance.addPostFrameCallback((_) => Future.delayed(const Duration(seconds: 2), _setup));
    widget.prefs.remove('pc_name'); // прежний выбор ПК по имени и адресу: теперь только привязанные
    widget.prefs.remove('pc_addr');
    final p = player.platform as NativePlayer;
    p.setProperty('profile', 'low-latency'); // минимальная буферизация
    // профиль ставит analyzeduration=0.1 с: подключившись посреди GOP, плеер не успевает найти SPS/PPS -> "could not open codec".
    // Ключевой кадр раз в секунду, поэтому анализируем 1.5 с; задержку в уже идущем потоке это не увеличивает.
    p.setProperty('demuxer-lavf-analyzeduration', '1.5');
    p.setProperty('demuxer-lavf-probesize', '2000000');
    // теперь в потоке есть звук: тайминг ведёт аудио, кадры, не успевшие к своему времени, пропускаются (untimed рассинхронил бы звук)
    p.setProperty('framedrop', 'vo');
    p.setProperty('audio-buffer', '0.2'); // профиль ставит 0: на Wi-Fi звук рвётся
    // профиль ставит 1 поток декодера: если у доски нет аппаратного декодера, 1080p H.264 в один поток встаёт колом
    p.setProperty('vd-lavc-threads', '4');
    p.setProperty('cache', 'no');
    p.setProperty('network-timeout', '5'); // оборванный поток -> завершение -> переподключение
    player.stream.position.listen((_) {
      if (!native) lastPos = DateTime.now();
    });
    player.stream.width.listen((w) => setState(() {
          if (native) return;
          hasVideo = (w ?? 0) > 0;
          if (hasVideo) {
            lost = false;
            detail = '';
            if (wantControl) {
              wantControl = false;
              _startControl();
            }
          }
        }));
    player.stream.completed.listen((c) {
      if (!c || native) return;
      setState(() {
        lost = true;
        status = 'Восстанавливаем соединение';
        detail = 'Компьютер прервал трансляцию';
      });
      _retrySoon();
    });
    // "could not open codec" приходит и при сбое аппаратного декодера, после которого mpv сам переходит на программный,
    // поэтому ошибка плеера - только текст на экране, а не повод перезапускать поток
    player.stream.error.listen((e) => setState(() => detail = 'Сообщение плеера для администратора: $e'));
    // пока открыт главный экран, обновляем доступность ПК
    Timer.periodic(const Duration(seconds: 3), (_) => picking ? _scan() : null);
    // IP ПК мог смениться, пока поток ещё идёт: сверяем раз в 10 с по host_id
    Timer.periodic(const Duration(seconds: 10), (_) async {
      final id = hostId;
      if (picking || busy || id == null) return;
      final m = (await findHosts([for (final h in hosts) h.addr], room)).where((p) => p.hostId == id);
      if (m.isNotEmpty && m.first.addr != addr && !picking) _connect();
    });
    // /host/info раз в 15 с во время показа: heartbeat и синхронизация отзыва, блокировки и прав
    Timer.periodic(const Duration(seconds: 15), (_) => _heartbeat());
    // нет картинки 8 с после открытия (ПК выключен, ошибка загрузки) - пробуем заново
    Timer.periodic(const Duration(seconds: 2), (_) {
      if (picking || busy || away) return;
      final now = DateTime.now();
      final frozen = hasVideo && lastPos != null && now.difference(lastPos!) > const Duration(seconds: 6);
      if ((!hasVideo && now.difference(lastOpen) > const Duration(seconds: 8)) || frozen) {
        lost = true;
        _connect();
      }
    });
    // свой IP: сеть могла смениться
    Future<void> ip() async {
      final v = await ownIp();
      if (mounted && v != myIp) setState(() => myIp = v);
    }
    ip();
    Timer.periodic(const Duration(seconds: 3), (_) => ip()); // список интерфейсов - дешёвый вызов, а новый IP нужен сразу
    // задержка копится запасом плеера (при подключении он набирает около 1,5 с и дальше так и отстаёт): догоняем эфир
    Timer.periodic(const Duration(milliseconds: 500), (_) async {
      if (picking || !hasVideo || away || native) return;
      final b = double.tryParse(await p.getProperty('demuxer-cache-duration').catchError((_) => ''));
      buffered = b;
      final want = catchUpSpeed(b, speed);
      if (want != speed) {
        speed = want;
        await p.setProperty('speed', '$want');
      }
    });
    // для разбора рывков: декодер (hwdec), реальная частота кадров и сколько кадров отброшено
    Timer.periodic(const Duration(seconds: 1), (_) async {
      if (!(bar || control) || !hasVideo) return;
      if (native) {
        final f = (nstats['fps'] as num?)?.toDouble();
        // на неподвижном экране ПК шлёт 2-3 кадра в секунду (неизменные пропускает): частоту показываем, только пока идёт движение
        final q = '$nw×$nh${f != null && f >= 10 ? ' · ${f.round()} к/с' : ''}';
        final s = '$nw×$nh · ${f?.toStringAsFixed(1) ?? '?'} к/с · декодер ${nstats['lag'] ?? '?'} мс · отставание приёма ${nstats['behind'] ?? '?'} мс · '
            'пропущено ${nstats['dropped'] ?? 0} · декодер ${nstats['hw'] == true ? 'аппаратный' : 'программный'} (${nstats['decoder'] ?? '?'}) · напрямую';
        if (mounted) {
          setState(() {
            stats = s;
            quality = q;
          });
        }
        return;
      }
      Future<String> g(String k) => p.getProperty(k).catchError((_) => '?');
      final fps = double.tryParse(await g('estimated-vf-fps'));
      final q = '${await g('width')}×${await g('height')}${fps != null && fps >= 10 ? ' · ${fps.round()} к/с' : ''}';
      final s = '${await g('width')}×${await g('height')} · '
          '${fps?.toStringAsFixed(1) ?? '?'} к/с · '
          '${buffered == null ? '' : 'запас ${buffered!.toStringAsFixed(1)} с · '}'
          'пропущено ${await g('decoder-frame-drop-count')}/${await g('frame-drop-count')} · декодер ${await g('hwdec-current')}';
      if (mounted) {
        setState(() {
          stats = s;
          quality = q;
        });
      }
    });
    _start();
  }

  Future<void> _start() async {
    await _loadHosts();
    await HostApi.listen(_onHostEvent); // события ПК: показ, остановка, отзыв
    // автоподключение к последнему ПК, если у него есть такое право; иначе главный экран
    final h = _byId(widget.prefs.getString('last_host'));
    if (!picking || notice != null) return; // команда или событие уже решили, что показывать
    if (h != null && _inRoom(h) && h.autoconnect && h.canView) {
      _select(h);
    } else {
      _scan();
    }
  }

  Future<void> _loadHosts() async {
    try {
      final l = await HostApi.hosts();
      if (mounted) setState(() => hosts = l);
    } catch (_) {}
  }

  Future<void> _onHostEvent(String event, Map args) async {
    final id = '${args['host_id']}';
    switch (event) {
      case 'pairSas':
        pairSas.value = '${args['sas']}';
      case 'revoked':
        _revoked(id);
      case 'adopted': // ПК администратора привязал доску по ключу Veyon (без кода)
        await _loadHosts();
      case 'castRequested': // ПК просит показать его экран на доске (/h/cast)
        await _loadHosts();
        final h = _byId(id);
        // ПК другого кабинета показ на эту доску не включит
        if (h == null || !mounted || !_inRoom(h)) return;
        Navigator.of(context).popUntil((r) => r.isFirst);
        await _stopVideo();
        _select(h, save: false);
      case 'stopRequested': // ПК просит остановить показ (/h/stop)
        if (hostId == id && !picking) _change();
    }
  }

  /// Список ПК и их доступность. Адрес привязки обновляется по host_id, права - раз в 15 с.
  Future<void> _scan() async {
    if (scanning) return;
    scanning = true;
    final l = await findHosts([for (final h in hosts) h.addr], room);
    scanning = false;
    if (!mounted || !picking) return;
    final now = DateTime.now();
    for (final s in l) {
      final h = _byId(s.hostId);
      if (h != null && h.addr != s.addr) await HostApi.setAddr(h.id, s.addr);
    }
    await _loadHosts();
    if (!mounted) return;
    setState(() => seen = {for (final s in l) s.hostId: s});
    for (final s in l) {
      final h = _byId(s.hostId);
      if (h == null || now.difference(infoAt[h.id] ?? DateTime.fromMillisecondsSinceEpoch(0)) < const Duration(seconds: 15)) continue;
      infoAt[h.id] = now;
      HostApi.info(h.id).then((r) {
        if (r['error'] == null) _loadHosts();
      }); // отзыв придёт событием revoked
    }
  }

  void _retrySoon() {
    retry?.cancel();
    retry = Timer(const Duration(seconds: 3), _connect);
  }

  Future<void> _connect() async {
    final id = hostId;
    if (busy || picking || away || id == null) return;
    busy = true;
    try {
      // ищем по host_id: у ПК мог смениться IP
      final m = (await findHosts([for (final h in hosts) h.addr], room)).where((p) => p.hostId == id).toList();
      if (m.isNotEmpty && m.first.addr != addr) {
        addr = m.first.addr;
        await HostApi.setAddr(id, addr!);
      }
      if (picking || hostId != id) return;
      setState(() {
        status = m.isEmpty
            ? 'Ожидаем ответа от компьютера'
            : lost
                ? 'Восстанавливаем соединение'
                : 'Подготавливаем трансляцию';
        if (m.isEmpty) detail = 'Компьютер не ответил на поиск в сети, пробуем последний адрес';
      });
      lastOpen = DateTime.now();
      lastPos = null; // позиция нового потока ещё не приходила
      // права и отзыв проверяются до открытия потока: ПК отвечает 403 без объяснений, а здесь понятно, что случилось
      final inf = await HostApi.info(id);
      if (picking || hostId != id) return;
      final e = inf['error'];
      if (e == 'revoked') return _revoked(id);
      if (e == 'net') return _retrySoon();
      if (e != null) return _denied('$e');
      if (!List.from(inf['perms'] ?? const []).contains('view')) return _denied('no permission: view');
      _loadHosts(); // свежие права на карточку
      ({String url, bool raw})? target;
      try {
        target = await HostApi.streamTarget(id); // свежий номер запроса на каждое подключение; ПК перед этим подтверждает подлинность
      } on HostError catch (e) {
        if (picking || hostId != id) return;
        if (e.code == 'net') return _retrySoon();
        if (e.code == 'none' || e.code == 'revoked') return _revoked(id);
        return _denied(e.code);
      }
      if (target == null) return _revoked(id);
      speed = 1;
      buffered = null;
      if (target.raw && nativeFails < 2 && await nv.ensure()) {
        // ПК умеет /stream2: кадры прямо в аппаратный декодер, без буферов плеера
        await player.stop();
        setState(() {
          native = true;
          nw = nh = 0;
          hasVideo = false;
        });
        await nv.open(target.url);
      } else {
        await nv.stop();
        if (native) setState(() => native = false);
        await (player.platform as NativePlayer).setProperty('speed', '1');
        await player.open(Media(target.url));
      }
    } finally {
      busy = false;
    }
  }

  /// Привязка удалена на ПК (или ПК не знает эту доску): забываем её и объясняем.
  void _revoked(String id) {
    final h = _byId(id);
    if (h == null) return; // уже обработано
    if (widget.prefs.getString('last_host') == id) widget.prefs.remove('last_host');
    if (!picking && hostId != id) { // показываем другой ПК: просто забываем этот
      setState(() => hosts = hosts.where((x) => x.id != id).toList());
      return;
    }
    _leave(() {
      hosts = hosts.where((x) => x.id != id).toList();
      notice = (
        'Компьютер отключил эту доску',
        '«${h.name}» больше не принимает эту доску: привязка удалена на компьютере. '
            'Чтобы снова показывать его экран, добавьте компьютер заново: на нём откройте код («Подключить доску» или «Добавить»), здесь - код.',
      );
    });
  }

  /// ПК отказал (блокировка, срок, нет права, несовместимая версия): показ остановлен, причина на экране.
  void _denied(String err) {
    final n = denyNotice(err);
    _leave(() => notice = n);
  }

  void _leave(VoidCallback f) {
    _stopControl();
    wantControl = false;
    retry?.cancel();
    barTimer?.cancel();
    _stopVideo();
    if (!mounted) return;
    setState(() {
      f();
      picking = true;
      hostId = null;
      hasVideo = false;
      bar = false;
    });
  }

  Future<void> _heartbeat() async {
    final id = hostId;
    if (picking || away || busy || id == null) return;
    final r = await HostApi.info(id);
    if (picking || hostId != id) return;
    final e = r['error'];
    if (e == 'revoked') return _revoked(id);
    if (e == 'net') return;
    if (e != null) return _denied('$e');
    final perms = List.from(r['perms'] ?? const []);
    if (!perms.contains('view')) return _denied('no permission: view');
    final can = perms.contains('control');
    if (control && !can) _stopControl(why: 'Компьютер отозвал право управления у этой доски');
    // управление всегда, если ПК разрешил: право выдали во время показа или сеанс оборвался (сеть) - включаем снова; занято другой доской - ждём
    if (can && !control && !starting && hasVideo && r['control_free'] != false) _startControl();
    _loadHosts();
  }

  /// [save] = false - показ по команде (админа или самого ПК): ПК, выбранный на устройстве, остаётся прежним.
  /// [control]: true - «Управление», false - «Просмотр», null - как разрешено ПК: управление включается само, как только пойдёт картинка.
  Future<void> _select(HostBinding h, {bool? control, bool save = true}) async {
    _stopControl();
    hostId = h.id;
    addr = h.addr.isEmpty ? null : h.addr;
    wantControl = control ?? h.canControl;
    nativeFails = 0;
    casting = !save;
    if (save) await widget.prefs.setString('last_host', h.id);
    setState(() {
      picking = false;
      hasVideo = false;
      lost = false;
      status = 'Подключаемся к компьютеру';
      detail = '';
    });
    _connect();
  }

  Future<void> _change() async {
    _stopControl();
    wantControl = false;
    barTimer?.cancel();
    retry?.cancel();
    await _stopVideo(); // закрывает поток, ПК перестаёт кодировать
    setState(() {
      picking = true;
      hasVideo = false;
      bar = false;
      seen = {};
      quality = '';
    });
    _scan();
  }

  void _toast(String t) {
    toastTimer?.cancel();
    setState(() => toast = t);
    toastTimer = Timer(const Duration(seconds: 6), () => mounted ? setState(() => toast = null) : null);
  }

  Future<void> _stopVideo() async {
    await player.stop();
    await nv.stop();
  }

  /// События NativeVideo: размер картинки, первый кадр, статистика, обрыв потока.
  void _onNative(Map<String, dynamic> e) {
    if (!mounted || !native) return;
    switch (e['t']) {
      case 'size':
        setState(() {
          nw = (e['w'] as num).toInt();
          nh = (e['h'] as num).toInt();
        });
      case 'playing':
        nativeFails = 0;
        setState(() {
          hasVideo = true;
          lost = false;
          detail = '';
          if (wantControl) {
            wantControl = false;
            _startControl();
          }
        });
      case 'stats':
        lastPos = DateTime.now();
        nstats = e;
      case 'ended':
        if (picking || away) return;
        final st = (e['status'] as num?)?.toInt() ?? 0;
        final body = '${e['body'] ?? ''}'.trim();
        if (st == 403 && (body.startsWith('revoked') || body.startsWith('unknown device'))) {
          final id = hostId;
          if (id != null) _revoked(id);
          return;
        }
        if (st == 403) return _denied(body);
        // декодер или поверхность не поднялись (не сеть): дважды подряд - запасной путь через mpv
        final err = '${e['error'] ?? ''}';
        if (!hasVideo && (err.contains('Codec') || err.contains('Illegal'))) nativeFails++;
        setState(() {
          hasVideo = false;
          lost = true;
          status = 'Восстанавливаем соединение';
          detail = 'Компьютер прервал трансляцию';
        });
        _retrySoon();
    }
  }

  /// Включает управление при том же плеере: поток не прерывается, открывается только сеанс /ctl.
  Future<void> _startControl() async {
    final id = hostId;
    if (id == null || control || starting || picking) return;
    if (!(_byId(id)?.canControl ?? false)) {
      _toast('Компьютер не разрешает этой доске управление. Включите право «Управление ПК» у этой доски в Veyon Master на компьютере.');
      return;
    }
    starting = true;
    late final ControlSession s;
    s = ControlSession(id, onEnd: (f) {
      if (ctl != s) return;
      if (f.code == 'unverified') return _denied('unverified');
      _stopControl(why: f.text);
      if (f.code == 'perm' || f.code == 'blocked' || f.code == 'expired') _loadHosts();
    });
    final f = await s.open(); // 409 busy, 403 нет права: ПК решает сам, даже если в списке право есть
    starting = false;
    if (!mounted) return;
    if (f != null) {
      if (f.code == 'revoked') return; // привязку уберёт событие revoked
      if (f.code == 'unverified') return _denied('unverified');
      if (f.code == 'perm') _loadHosts();
      return _toast(f.text);
    }
    if (picking || hostId != id) return unawaited(s.close());
    setState(() {
      ctl = s;
      control = true;
      bar = false;
    });
  }

  /// Выключает управление: кнопки отпускаются, сеанс закрывается, трансляция идёт дальше. [why] - причина на экране.
  void _stopControl({String? why}) {
    final s = ctl;
    ctl = null;
    layerKey.currentState?.release(); // отпускание кнопок уходит до /ctl/close
    if (s != null) unawaited(s.close());
    if (!mounted) return;
    if (control) setState(() => control = false);
    if (why != null) _toast(why);
  }

  void _showBar() {
    setState(() => bar = true);
    barTimer?.cancel();
    barTimer = Timer(const Duration(seconds: 5), () => mounted ? setState(() => bar = false) : null);
  }

  Future<void> _remove(HostItem it) async {
    if (!await confirmRemove(context, it.name)) return;
    await HostApi.remove(it.id);
    if (widget.prefs.getString('last_host') == it.id) await widget.prefs.remove('last_host');
    await _loadHosts();
  }

  List<HostItem> _items() {
    final last = widget.prefs.getString('last_host');
    return [
      for (final h in hosts.where(_inRoom))
        HostItem(id: h.id, name: h.name, addr: seen[h.id]?.addr ?? h.addr, online: seen.containsKey(h.id), canControl: h.canControl, last: h.id == last),
    ]..sort((a, b) => a.last == b.last ? a.name.compareTo(b.name) : (a.last ? -1 : 1));
  }

  @override
  Widget build(BuildContext context) => Scaffold(
        backgroundColor: Colors.black,
        resizeToAvoidBottomInset: false, // клавиатура ввода текста не должна сжимать картинку: по ней считаются координаты касаний
        body: Stack(children: [
          Positioned.fill(child: _main()),
          // сообщение админа - поверх всего, включая трансляцию
          Positioned.fill(
            child: AnimatedSwitcher(
              duration: Motion.base,
              child: message == null
                  ? const SizedBox.shrink()
                  : MessageView(key: ValueKey(message), text: message!, onClose: () => setState(() => message = null)),
            ),
          ),
          if (toast != null) Positioned.fill(child: IgnorePointer(child: ToastPill(text: toast!))),
        ]),
      );

  Widget _main() => AnimatedSwitcher(
        duration: Motion.slow,
        child: notice != null
            ? NoticeView(
                key: ValueKey(notice),
                title: notice!.$1,
                text: notice!.$2,
                button: 'К списку компьютеров',
                onClose: () => setState(() => notice = null),
              )
            : picking
                ? HostsView(
                    key: const ValueKey('hosts'),
                    items: _items(),
                    deviceIp: myIp,
                    onView: (it) => _select(_byId(it.id)!), // управление включится само, если ПК разрешил
                    onControl: (it) => _select(_byId(it.id)!, control: true),
                    onAdd: () async {
                      // привязка только по ключу Veyon (Configurator), без кода; там же компьютер кабинета
                      await showKeyDialog(context);
                      if (mounted) setState(() {});
                      _scan();
                    },
                    onRemove: _remove,
                  )
                : _stream(),
      );

  // ---------- экран трансляции ----------

  Widget _stream() {
    return Stack(key: const ValueKey('stream'), children: [
      Positioned.fill(
        child: native && nv.textureId != null
            ? NativeSurface(textureId: nv.textureId!, width: nw, height: nh)
            : Video(controller: controller, controls: NoVideoControls, fill: Colors.black),
      ),
      Positioned.fill(
        child: control && ctl != null
            ? ControlLayer(
                key: layerKey,
                session: ctl!,
                title: name != null ? roomTitle(name!) : (addr ?? ''),
                videoSize: () {
                  if (native) return (nw, nh);
                  final w = player.state.width ?? 0, h = player.state.height ?? 0;
                  return w > 0 && h > 0 ? (w, h) : (ctl?.source ?? (0, 0)); // плеер размер не отдал - берём размер области с ПК
                },
                onExit: _stopControl,
                quality: quality,
                onChangeHost: _change,
              )
            : GestureDetector(behavior: HitTestBehavior.translucent, onTap: _showBar),
      ),
      // экран подключения исчезает, как только пришёл первый кадр; его анимации при этом останавливаются
      Positioned.fill(
        child: AnimatedSwitcher(
          duration: Motion.base,
          child: hasVideo
              ? const SizedBox.shrink()
              : ConnectingView(
                  name: name,
                  addr: addr,
                  lost: lost,
                  status: status.isEmpty ? 'Подключаемся к компьютеру' : status,
                  detail: detail,
                  deviceIp: myIp,
                  onChange: _change,
                ),
        ),
      ),
      if (hasVideo && !control)
        Positioned(
          top: 0,
          left: 0,
          right: 0,
          child: StreamOverlay(
            visible: bar,
            title: name != null ? roomTitle(name!) + (roomTitle(name!) != name ? ' · $name' : '') : (addr ?? ''),
            stats: stats,
            deviceIp: myIp,
            onControl: (_byId(hostId)?.canControl ?? false) ? _startControl : null,
            onChange: _change,
          ),
        ),
    ]);
  }
}

// ---------- сопряжение с ПК по коду (с 1.6.1 не открывается: привязка только по ключу Veyon) ----------

/// Закрывается результатом - host_id привязанного ПК (или null, если вышли назад).
class PairPage extends StatefulWidget {
  const PairPage({super.key});
  @override
  State<PairPage> createState() => _PairPageState();
}

class _PairPageState extends State<PairPage> {
  List<SeenHost> found = [];
  bool busy = false;
  String? error, ip;
  Timer? poll;
  bool scanning = false;

  @override
  void initState() {
    super.initState();
    _scan();
    poll = Timer.periodic(const Duration(seconds: 2), (_) => _scan());
    ownIp().then((v) => mounted ? setState(() => ip = v) : null);
  }

  @override
  void dispose() {
    poll?.cancel();
    super.dispose();
  }

  Future<void> _scan() async {
    if (scanning || busy) return;
    scanning = true;
    // общего поиска ПК по сети нет: компьютер кабинета вводит админ («Ключ администратора»)
    final l = <SeenHost>[];
    scanning = false;
    if (mounted && !busy) setState(() => found = l);
  }

  Future<void> _submit(String addr, String code) async {
    pairSas.value = null;
    setState(() {
      busy = true;
      error = null;
    });
    final r = await HostApi.pair(addr, code); // ждёт, пока на ПК нажмут «Привязать» (до ~95 с)
    pairSas.value = null;
    if (!mounted) return;
    if (r.ok) {
      Navigator.of(context).pop(r.hostId);
    } else {
      setState(() {
        busy = false;
        error = r.error == 'cancel' ? null : pairError(r.error);
      });
    }
  }

  @override
  Widget build(BuildContext context) => Scaffold(
        body: ValueListenableBuilder<String?>(
          valueListenable: pairSas,
          builder: (_, sas, _) => PairView(
            found: [for (final h in found) Candidate(h.name, h.addr)],
            busy: busy,
            error: error,
            deviceIp: ip,
            sas: sas,
            onSubmit: _submit,
            onCancel: HostApi.cancelPair,
            onClose: () => Navigator.of(context).pop(),
          ),
        ),
      );
}
