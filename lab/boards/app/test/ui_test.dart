import 'package:board_viewer/ui.dart';
import 'package:flutter/widgets.dart';
import 'package:flutter_test/flutter_test.dart';

void main() {
  test('parseAddress: IP, порт, полный адрес потока, ошибки', () {
    expect(parseAddress('192.168.0.10'), '192.168.0.10:8765');
    expect(parseAddress(' 192.168.0.10:8766 '), '192.168.0.10:8766');
    expect(parseAddress('http://192.168.0.108:8765/stream'), '192.168.0.108:8765');
    expect(parseAddress(''), isNull);
    expect(parseAddress('teacher-605'), isNull);
    expect(parseAddress('192.168.0'), isNull);
    expect(parseAddress('192.168.0.256'), isNull);
    expect(parseAddress('192.168.0.10:0'), isNull);
    expect(parseAddress('192.168.0.10:70000'), isNull);
  });

  test('roomTitle: номер кабинета из имени ПК', () {
    expect(roomTitle('teacher-605'), 'Кабинет 605');
    expect(roomTitle('Rombik'), 'Rombik');
    expect(roomTitle('DESKTOP-4K2J'), 'DESKTOP-4K2J'); // цифры внутри имени - не кабинет
    expect(roomTitle('POCO M4 Pro'), 'POCO M4 Pro');
    expect(plate('teacher_605'), ('605', 'teacher'));
    expect(plate('Кабинет 301'), ('301', 'Кабинет'));
    expect(plate('Maxon AR-65 605'), ('605', 'Maxon AR-65'));
  });

  test('layoutOf: телефон, телефон боком, доска', () {
    expect(layoutOf(const Size(360, 800)), Layout.compact);
    expect(layoutOf(const Size(800, 360)), Layout.landscape);
    expect(layoutOf(const Size(1280, 720)), Layout.wide);
    expect(layoutOf(const Size(960, 540)), Layout.wide);
  });
}
