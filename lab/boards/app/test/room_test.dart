// Компьютер кабинета: доска показывает только ПК с этим именем или IP (lib/host.dart isRoomHost).
import 'package:board_viewer/host.dart';
import 'package:flutter_test/flutter_test.dart';

void main() {
  test('без компьютера кабинета подходит любой', () {
    expect(isRoomHost('', name: 'Teacher-605', addr: '192.168.0.50:8765'), isTrue);
  });
  test('совпадение по имени без учёта регистра', () {
    expect(isRoomHost('teacher-604', name: 'Teacher-604', addr: '192.168.0.189:8765'), isTrue);
    expect(isRoomHost('Teacher-604', name: 'Teacher-605', addr: '192.168.0.50:8765'), isFalse);
  });
  test('совпадение по IP', () {
    expect(isRoomHost('192.168.0.189', name: 'ПК', addr: '192.168.0.189:8765'), isTrue);
    expect(isRoomHost('192.168.0.189', name: 'ПК', addr: '192.168.0.18:8765'), isFalse);
  });
  test('IP отличается от имени', () {
    expect(isIpv4('192.168.0.189'), isTrue);
    expect(isIpv4('Teacher-604'), isFalse);
  });
}
