import 'dart:async';
import 'dart:io';

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:media_kit/media_kit.dart';
import 'package:media_kit_video/media_kit_video.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'control.dart';
import 'control_layer.dart';
import 'control_ui.dart';
import 'files_ui.dart';
import 'host.dart';
import 'share.dart';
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
  String? toast; // короткое сообщение внизу экрана (причина отказа управления, ошибка открытия файла)
  Timer? toastTimer;
  bool filesTab = false; // на главном экране открыта вкладка «Файлы»
  List<Transfer> transfers = [];
  String? fileTarget; // ПК, на который отправляем файлы
  bool throttled = false; // передачам файлов сообщено, что идёт показ экрана
  bool picking = true; // показан главный экран со списком ПК
  (String, String)? notice; // пояснение на весь экран: отзыв привязки, отказ ПК
  bool hasVideo = false;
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
      if (!picking) player.stop(); // ПК перестаёт кодировать, пока приложение не на экране
    }
  }

  @override
  void initState() {
    super.initState();
    WidgetsBinding.instance.addObserver(this);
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
    player.stream.position.listen((_) => lastPos = DateTime.now());
    player.stream.width.listen((w) => setState(() {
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
      if (!c) return;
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
      final m = (await discoverHosts()).where((p) => p.hostId == id);
      if (m.isNotEmpty && m.first.addr != addr && !picking) _connect();
    });
    // /host/info раз в 15 с во время показа: heartbeat и синхронизация отзыва, блокировки и прав
    Timer.periodic(const Duration(seconds: 15), (_) => _heartbeat());
    // нет картинки 8 с после открытия (ПК выключен, ошибка загрузки) - пробуем заново
    Timer.periodic(const Duration(seconds: 2), (_) {
      final on = !picking && hasVideo && !away; // идёт показ: файлы отправляются медленнее, чтобы не рвать картинку
      if (on != throttled) {
        throttled = on;
        ShareApi.throttle(on);
      }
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
    // для разбора рывков: декодер (hwdec), реальная частота кадров и сколько кадров отброшено
    Timer.periodic(const Duration(seconds: 1), (_) async {
      if (!bar || !hasVideo) return;
      Future<String> g(String k) => p.getProperty(k).catchError((_) => '?');
      final s = '${await g('width')}×${await g('height')} · '
          '${double.tryParse(await g('estimated-vf-fps'))?.toStringAsFixed(1) ?? '?'} к/с · '
          'пропущено ${await g('decoder-frame-drop-count')}/${await g('frame-drop-count')} · декодер ${await g('hwdec-current')}';
      if (mounted) setState(() => stats = s);
    });
    _start();
  }

  Future<void> _start() async {
    await _loadHosts();
    await HostApi.listen(_onHostEvent); // события ПК: показ, остановка, отзыв
    ShareApi.list().then((l) => mounted ? setState(() => transfers = l) : null);
    // автоподключение к последнему ПК, если у него есть такое право; иначе главный экран
    final h = _byId(widget.prefs.getString('last_host'));
    if (!picking || notice != null) return; // команда или событие уже решили, что показывать
    if (h != null && h.autoconnect && h.canView) {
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
      case 'castRequested': // ПК просит показать его экран на доске (/h/cast)
        await _loadHosts();
        final h = _byId(id);
        if (h == null || !mounted) return;
        Navigator.of(context).popUntil((r) => r.isFirst);
        await player.stop();
        _select(h, save: false);
      case 'stopRequested': // ПК просит остановить показ (/h/stop)
        if (hostId == id && !picking) _change();
      case 'shareChanged': // передача файла: новая, продвинулась или закончилась
        if (mounted) setState(() => transfers = mergeTransfer(transfers, Transfer.fromMap(args)));
    }
  }

  /// Список ПК и их доступность. Адрес привязки обновляется по host_id, права - раз в 15 с.
  Future<void> _scan() async {
    if (scanning) return;
    scanning = true;
    final l = await discoverHosts();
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
      final m = (await discoverHosts()).where((p) => p.hostId == id).toList();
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
      String? url;
      try {
        url = await HostApi.streamUrl(id); // свежий номер запроса на каждое подключение; ПК перед этим подтверждает подлинность
      } on HostError catch (e) {
        if (picking || hostId != id) return;
        if (e.code == 'net') return _retrySoon();
        if (e.code == 'none' || e.code == 'revoked') return _revoked(id);
        return _denied(e.code);
      }
      if (url == null) return _revoked(id);
      await player.open(Media(url));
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
            'Чтобы снова показывать его экран, добавьте компьютер заново: на нём «Добавить» (Veyon Master или CaspianScreen), здесь - код.',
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
    player.stop();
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
    if (control && !perms.contains('control')) _stopControl(why: 'Компьютер отозвал право управления у этой доски');
    _loadHosts();
  }

  /// [save] = false - показ по команде (админа или самого ПК): ПК, выбранный на устройстве, остаётся прежним.
  Future<void> _select(HostBinding h, {bool control = false, bool save = true}) async {
    _stopControl();
    hostId = h.id;
    addr = h.addr.isEmpty ? null : h.addr;
    wantControl = control;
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
    await player.stop(); // закрывает поток, ПК перестаёт кодировать
    setState(() {
      picking = true;
      hasVideo = false;
      bar = false;
      seen = {};
    });
    _scan();
  }

  void _toast(String t) {
    toastTimer?.cancel();
    setState(() => toast = t);
    toastTimer = Timer(const Duration(seconds: 6), () => mounted ? setState(() => toast = null) : null);
  }

  /// Включает управление при том же плеере: поток не прерывается, открывается только сеанс /ctl.
  Future<void> _startControl() async {
    final id = hostId;
    if (id == null || control || starting || picking) return;
    if (!(_byId(id)?.canControl ?? false)) {
      _toast('Компьютер не разрешает этой доске управление. Включите право «Управление» в окне CaspianScreen на компьютере.');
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

  Future<void> _openPair() async {
    final id = await Navigator.of(context).push<String>(_fade(const PairPage()));
    await _loadHosts();
    if (id != null) {
      await widget.prefs.setString('last_host', id);
      if (mounted) setState(() => notice = null);
    }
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
      for (final h in hosts)
        HostItem(id: h.id, name: h.name, addr: seen[h.id]?.addr ?? h.addr, online: seen.containsKey(h.id), canControl: h.canControl, last: h.id == last),
    ]..sort((a, b) => a.last == b.last ? a.name.compareTo(b.name) : (a.last ? -1 : 1));
  }

  // ---------- файлы ----------

  List<FileTarget> _targets() => [
        for (final h in hosts) FileTarget(id: h.id, name: h.name, canSend: canSendFiles(h), online: seen.containsKey(h.id)),
      ];

  Future<void> _pickFiles() async {
    final id = fileTarget ?? widget.prefs.getString('last_host') ?? hosts.firstOrNull?.id;
    if (id == null) return;
    if (!await ShareApi.pick(id)) _toast('На этой доске нет системного окна выбора файлов.');
  }

  Future<void> _openFile(String id) async {
    final e = await ShareApi.open(id);
    if (e != null) _toast(openError(e));
  }

  // Отправка файлов на ПК пока выключена (по просьбе): вкладок «Компьютеры / Файлы» нет, экран «Файлы» недоступен.
  // Чтобы вернуть: вернуть MainTabs(files: filesTab, active: ..., onChanged: ...) и filesTab = false -> по вкладке.
  static const bool filesEnabled = false;
  Widget? _tabs() => filesEnabled
      ? MainTabs(files: filesTab, active: transfers.where((t) => t.active).length, onChanged: (f) => setState(() => filesTab = f))
      : null;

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
            : picking && filesTab && filesEnabled
                ? FilesView(
                    key: const ValueKey('files'),
                    tabs: _tabs() ?? const SizedBox.shrink(),
                    targets: _targets(),
                    target: fileTarget ?? widget.prefs.getString('last_host') ?? hosts.firstOrNull?.id,
                    transfers: transfers,
                    onTarget: (id) => setState(() => fileTarget = id),
                    onPick: _pickFiles,
                    onCancel: ShareApi.cancel,
                    onRetry: ShareApi.retry,
                    onOpen: _openFile,
                    onDelete: (id) {
                      ShareApi.delete(id);
                      setState(() => transfers = transfers.where((t) => t.id != id).toList());
                    },
                    onClear: () {
                      ShareApi.clear();
                      setState(() => transfers = transfers.where((t) => t.active).toList());
                    },
                    onAdd: _openPair,
                  )
            : picking
                ? HostsView(
                    key: const ValueKey('hosts'),
                    tabs: _tabs(),
                    items: _items(),
                    deviceIp: myIp,
                    onView: (it) => _select(_byId(it.id)!),
                    onControl: (it) => _select(_byId(it.id)!, control: true),
                    onAdd: _openPair,
                    onRemove: _remove,
                  )
                : _stream(),
      );

  // ---------- экран трансляции ----------

  Widget _stream() {
    return Stack(key: const ValueKey('stream'), children: [
      Positioned.fill(child: Video(controller: controller, controls: NoVideoControls, fill: Colors.black)),
      Positioned.fill(
        child: control && ctl != null
            ? ControlLayer(
                key: layerKey,
                session: ctl!,
                title: name != null ? roomTitle(name!) : (addr ?? ''),
                videoSize: () => (player.state.width ?? 0, player.state.height ?? 0),
                onExit: _stopControl,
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

Route<R> _fade<R>(Widget page) => PageRouteBuilder<R>(
      transitionDuration: Motion.slow,
      reverseTransitionDuration: Motion.base,
      pageBuilder: (_, _, _) => page,
      transitionsBuilder: (_, a, _, child) => FadeTransition(opacity: CurvedAnimation(parent: a, curve: Motion.curve), child: child),
    );

// ---------- сопряжение с ПК ----------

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
    final l = (await discoverHosts()).where((h) => h.pairing).toList();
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
