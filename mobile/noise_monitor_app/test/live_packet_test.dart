import 'package:flutter_test/flutter_test.dart';
import 'package:noise_monitor_app/ble/protocol.dart';

// Same bytes as the firmware encoder test (test/test_noise_ble/test_main.cpp).
const golden = [
  0x01, 0x02, 0x2F, 0x37, 0x41, //
  0xA1, 0x02, 0x9A, 0x02, 0xF6, 0x02, 0x36, 0x02, //
  0x03, 0x00, 0x2A, 0x00, //
  0x01, 0x12, // learning: listening, 18 s left
];

void main() {
  test('decodes the golden packet', () {
    final p = LivePacket.decode(golden)!;
    expect(p.level, NoiseLevel.loud);
    expect(p.running, isTrue);
    expect(p.micOk, isTrue);
    expect(p.hasReading, isTrue);
    expect(p.beeping, isTrue);
    expect(p.silenced, isFalse);
    expect(p.hasAlerted, isTrue);
    expect(p.moderateDb, 55);
    expect(p.loudDb, 65);
    expect(p.currentDb, closeTo(67.3, 0.001));
    expect(p.smoothedDb, closeTo(66.6, 0.001));
    expect(p.peakDb, closeTo(75.8, 0.001));
    expect(p.averageDb, closeTo(56.6, 0.001));
    expect(p.alertCount, 3);
    expect(p.secondsSinceAlert, 42);
    expect(p.learning, isTrue);
    expect(p.learnSecondsLeft, 18);
  });

  test('17-byte packets from older firmware still decode', () {
    final p = LivePacket.decode(golden.sublist(0, 17))!;
    expect(p.learnState, 0);
    expect(p.learning, isFalse);
    expect(p.alertCount, 3);
  });

  test('no alert yet decodes as null', () {
    final bytes = List<int>.of(golden);
    bytes[15] = 0xFF;
    bytes[16] = 0xFF;
    expect(LivePacket.decode(bytes)!.secondsSinceAlert, isNull);
  });

  test('negative tenths decode as signed', () {
    final bytes = List<int>.of(golden);
    bytes[5] = 0xF1;
    bytes[6] = 0xFF;
    expect(LivePacket.decode(bytes)!.currentDb, closeTo(-1.5, 0.001));
  });

  test('rejects short packets and unknown versions', () {
    expect(LivePacket.decode(golden.sublist(0, 16)), isNull);
    final v2 = List<int>.of(golden)..[0] = 2;
    expect(LivePacket.decode(v2), isNull);
  });

  test('longer packets (future fields) still decode', () {
    expect(LivePacket.decode([...golden, 0x00, 0x00]), isNotNull);
  });
}
