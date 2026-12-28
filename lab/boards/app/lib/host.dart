// Привязки доски к ПК (Host): обёртка над MethodChannel "caspian/host" и проверка своих ПК запросом discovery v2 (docs/PROTOCOL.md §4).
// Ключи, подпись и сопряжение - в Kotlin (HostLink.kt); здесь только вызовы и данные для интерфейса.
import 'dart:async';
import 'dart:convert';
import 'dart:io';

import 'package:flutter/foundation.dart';
import 'package:flutter/services.dart';

const discoveryPort = 41234; // тот же номер в pc/server.py
const hostChannel = MethodChannel('caspian/host'); // MainActivity.kt

/// Привязка к ПК, как её хранит Kotlin. perms - копия прав с последнего опроса /host/info.
class HostBinding {
  const HostBinding({required this.id, required this.name, required this.addr, required this.perms, required this.syncedAt});
  final String id, name;
  final String addr; // последний известный "ip:порт"
  final List<String> perms;
  final int syncedAt; // миллисекунды Unix
  bool get canView => perms.contains('view');
  bool get canControl => perms.contains('control');
  bool get autoconnect => perms.contains('autoconnect');

  factory HostBinding.fromMap(Map m) => HostBinding(
        id: '${m['host_id']}',
        name: '${m['name'] ?? ''}',
        addr: '${m['addr'] ?? ''}',
        perms: [for (final p in (m['perms'] as List? ?? const [])) '$p'],
        syncedAt: (m['synced_at'] as num?)?.toInt() ?? 0,
      );
}

/// Догоняем прямой эфир: плеер накопил лишнее [buffered] секунд - играет чуть быстрее, пока запас не кончится.
/// Два порога, чтобы скорость не дёргалась. [buffered] == null - плеер не отдал запас: скорость обычная.
double catchUpSpeed(double? buffered, double current) {
  if (buffered == null || buffered < 0.2) return 1;
  return buffered > 0.5 ? 1.15 : current;
}

/// ПК, ответивший на поиск. pairing - у него сейчас открыто окно сопряжения.
class SeenHost {
  const SeenHost(this.hostId, this.name, this.host, this.port, this.pairing);
  final String hostId, name, host;
  final int port;
  final bool pairing;
  String get addr => '$host:$port';
}

/// Ответ discovery v2: `CSHOST2:порт:host_id:flags:имя` (имя последним: в нём может быть двоеточие). Чужое - null.
SeenHost? parseHostReply(String text, String ip) {
  final p = text.split(':');
  if (p.length < 5 || p[0] != 'CSHOST2') return null;
  final port = int.tryParse(p[1]);
  if (port == null || port < 1 || port > 65535 || p[2].isEmpty) return null;
  final name = p.skip(4).join(':').trim();
  return SeenHost(p[2], name.isEmpty ? ip : name, ip, port, p[3].contains('p'));
}

/// «Компьютер кабинета» (вводит админ в окне «Ключ администратора»): имя ПК, например Teacher-604, или IP.
/// Пусто - не задан: доска показывает все свои привязки. Хранится в SharedPreferences.
const roomHostKey = 'room_host';

bool isIpv4(String s) => InternetAddress.tryParse(s.trim())?.type == InternetAddressType.IPv4;

/// Привязка - это компьютер кабинета: совпадает имя (без учёта регистра) или IP. Без заданного кабинета подходит любая.
bool isRoomHost(String room, {required String name, required String addr}) {
  final r = room.trim().toLowerCase();
  if (r.isEmpty) return true;
  return name.trim().toLowerCase() == r || addr.split(':').first == r;
}

/// Ищет только свои ПК, без общего поиска по сети: прямой запрос SCREENCAST2? на последние адреса привязок и на IP кабинета.
/// Если компьютер кабинета задан именем, запрос по имени рассылается и по сети, но принимается только ответ ПК с этим именем
/// (Android не находит имена Windows через DNS) - другие ПК в список не попадают.
Future<List<SeenHost>> findHosts(Iterable<String> addrs, String room, {Duration wait = const Duration(milliseconds: 900)}) async {
  RawDatagramSocket? s;
  final found = <String, SeenHost>{};
  final ips = <String>{for (final a in addrs) a.split(':').first}..removeWhere((e) => !isIpv4(e));
  final r = room.trim();
  if (isIpv4(r)) ips.add(r);
  final byName = r.isNotEmpty && !isIpv4(r) ? r.toLowerCase() : null;
  try {
    s = await RawDatagramSocket.bind(InternetAddress.anyIPv4, 0);
    s.broadcastEnabled = byName != null;
    s.listen((e) {
      final d = s!.receive();
      if (e != RawSocketEvent.read || d == null) return;
      final h = parseHostReply(utf8.decode(d.data, allowMalformed: true), d.address.address);
      if (h == null) return;
      // свой ПК: ответил с адреса привязки или кабинета, либо это ПК с именем кабинета
      if (ips.contains(h.host) || (byName != null && h.name.trim().toLowerCase() == byName)) found[h.hostId] = h;
    });
    final targets = <InternetAddress>[for (final ip in ips) InternetAddress(ip)];
    if (byName != null) {
      // Windows-имя в сети без DNS: тот же запрос всем, ответ берётся только от ПК с этим именем
      targets.add(InternetAddress('255.255.255.255'));
      final subnets = <String>{};
      for (final i in await NetworkInterface.list(type: InternetAddressType.IPv4)) {
        for (final a in i.addresses) {
          final o = a.rawAddress;
          if (o[0] == 127 || (o[0] == 169 && o[1] == 254)) continue; // loopback и "нет DHCP"
          if (subnets.add('${o[0]}.${o[1]}.${o[2]}')) {
            for (var h = 1; h <= 255; h++) {
              targets.add(InternetAddress.fromRawAddress(Uint8List.fromList([o[0], o[1], o[2], h])));
            }
          }
        }
      }
    }
    for (final t in targets) {
      s.send(utf8.encode('SCREENCAST2?'), t, discoveryPort);
    }
    await Future.delayed(wait);
  } catch (_) {
    // нет сети - вернём то, что успели собрать
  } finally {
    s?.close();
  }
  return found.values.toList()..sort((a, b) => a.name.compareTo(b.name));
}

/// SAS текущего сопряжения (4 цифры): Kotlin присылает событием pairSas сразу после обмена ключами, экран сопряжения показывает его, пока ПК ждёт решения.
final pairSas = ValueNotifier<String?>(null);

/// Итог сопряжения: ok или код ошибки (текст - [pairError]).
class PairResult {
  const PairResult.ok(this.hostId, this.name)
      : ok = true,
        error = null;
  const PairResult.fail(this.error)
      : ok = false,
        hostId = null,
        name = null;
  final bool ok;
  final String? hostId, name, error;
}

/// Понятный текст ошибки сопряжения по коду из HostLink.pair.
String pairError(String? code) => switch (code) {
      'addr' => 'Адрес не похож на IP. Пример: 192.168.0.10 или 192.168.0.10:8765',
      'code' => 'Введите 6 цифр кода с экрана компьютера',
      'net' => 'Компьютер не отвечает. Проверьте адрес и что доска и компьютер в одной сети.',
      'off' => 'На компьютере не открыт код. Откройте код в Veyon Master («Подключить доску» или «Добавить») или в CaspianScreen («Добавить устройство»).',
      'limit' => 'Компьютер сейчас занят другим запросом или попыток было слишком много. Подождите минуту и повторите.',
      'bad_code' => 'Неверный код. Проверьте цифры на экране компьютера.',
      'denied' => 'Компьютер отклонил привязку.',
      'timeout' => 'Время вышло: на компьютере не нажали «Привязать». Повторите с новым кодом.',
      'tag' => 'Не удалось подтвердить компьютер. Начните сопряжение заново.',
      _ => 'Компьютер ответил неожиданно. Обновите CaspianScreen на компьютере и приложение на доске.',
    };

/// Что показать на весь экран, когда ПК отказал: текст отказа из /host/info (docs/PROTOCOL.md §2) -> (заголовок, пояснение).
(String, String) denyNotice(String err) {
  final e = err.trim();
  if (e == 'proto') {
    return ('Обновите приложение', 'Версии CaspianScreen на компьютере и на доске несовместимы. Обновите приложение на доске или программу на компьютере.');
  }
  if (e == 'unverified') return ('ПК не подтвердил подлинность', 'ПК не подтвердил подлинность. Возможна подмена, обратитесь к администратору.');
  if (e.startsWith('blocked')) return ('Доска заблокирована', 'Администратор компьютера заблокировал эту доску. Обратитесь к нему.');
  if (e.startsWith('expired')) return ('Срок доступа истёк', 'Временное разрешение для этой доски закончилось. Попросите администратора компьютера выдать новое.');
  if (e.startsWith('no permission')) return ('Нет права на показ', 'Компьютер не разрешает этой доске смотреть его экран. Включите право «Просмотр» в окне CaspianScreen на компьютере.');
  return ('Компьютер не принял запрос', 'Проверьте, что время на доске и компьютере совпадает. Если не помогает, удалите компьютер из списка и добавьте заново. Ответ компьютера: $e');
}

/// Отказ Kotlin выдать адрес потока: code как у {error} в [HostApi.info].
class HostError implements Exception {
  const HostError(this.code);
  final String code;
  @override
  String toString() => 'HostError($code)';
}

/// Вызовы Kotlin. Подпись и ключи остаются там: сюда приходит только готовый подписанный адрес и результаты.
abstract final class HostApi {
  static Future<List<HostBinding>> hosts() async {
    final l = await hostChannel.invokeMethod<List>('hosts') ?? const [];
    return [for (final m in l) HostBinding.fromMap(m as Map)];
  }

  static Future<PairResult> pair(String addr, String code) async {
    try {
      final m = await hostChannel.invokeMethod<Map>('pair', {'addr': addr, 'code': code}) ?? const {};
      return m['ok'] == true ? PairResult.ok('${m['host_id']}', '${m['name']}') : PairResult.fail('${m['error']}');
    } catch (_) {
      return const PairResult.fail('proto');
    }
  }

  /// Отмена ожидания решения на ПК: pair() завершится ошибкой cancel.
  static Future<void> cancelPair() async {
    try {
      await hostChannel.invokeMethod('cancelPair');
    } catch (_) {}
  }

  static Future<void> remove(String id) => hostChannel.invokeMethod('remove', {'host_id': id});

  /// Подписанный адрес потока со свежим номером запроса: на каждое подключение плеера - новый вызов.
  /// Kotlin сначала проверяет подлинность ПК; не прошла - [HostError] (code: unverified, net, revoked, none или текст отказа ПК).
  static Future<String?> streamUrl(String id) async => (await streamTarget(id))?.url;

  /// То же и признак raw: ПК умеет /stream2 (кадры без MPEG-TS) - тогда играет NativeVideo, иначе обычный плеер.
  static Future<({String url, bool raw})?> streamTarget(String id) async {
    final m = await hostChannel.invokeMethod<Map>('streamUrl', {'host_id': id});
    final e = m?['error'];
    if (e != null) throw HostError('$e');
    final u = m?['url'] as String?;
    return u == null ? null : (url: u, raw: m?['raw'] == true);
  }

  /// {perms, name, version, proto, expires, streaming, control_free, features} или {error: revoked|proto|net|<отказ ПК>}.
  static Future<Map<String, dynamic>> info(String id) async {
    try {
      final m = await hostChannel.invokeMethod<Map>('info', {'host_id': id});
      return Map<String, dynamic>.from(m ?? {'error': 'net'});
    } catch (_) {
      return {'error': 'net'};
    }
  }

  /// Подписанный запрос к ПК (/ctl/*): {status, body[, revoked]}. status 0 - сети нет. bodyJson уходит как есть и входит в подпись.
  static Future<Map<String, dynamic>> request(String id, String method, String path,
      {Map<String, String> params = const {}, String? bodyJson}) async {
    try {
      final m = await hostChannel.invokeMethod<Map>(
          'request', {'host_id': id, 'method': method, 'path': path, 'params': params, 'body': bodyJson});
      return Map<String, dynamic>.from(m ?? {'status': 0, 'body': ''});
    } catch (_) {
      return {'status': 0, 'body': ''};
    }
  }

  static Future<bool> setAddr(String id, String addr) async =>
      await hostChannel.invokeMethod<bool>('setAddr', {'host_id': id, 'addr': addr}) ?? false;

  /// Подписывается на события Kotlin: pairSas {sas}, castRequested {host_id, addr}, stopRequested {host_id}, revoked {host_id}.
  static Future<void> listen(void Function(String event, Map args) onEvent) async {
    hostChannel.setMethodCallHandler((c) async => onEvent(c.method, c.arguments as Map? ?? const {}));
    await hostChannel.invokeMethod('ready'); // Kotlin отдаёт то, что пришло, пока Dart запускался
  }
}
