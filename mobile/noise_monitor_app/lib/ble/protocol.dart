// BLE protocol shared with the firmware (src/app/noise/noise_ble_protocol.h).
// Byte layout: docs/ble-protocol.md. Keep both sides in sync.

import 'dart:typed_data';

class NoiseUuids {
  static const service = '7a1e0001-5c3b-4f2a-9d1e-6b8c4e2f9a10';
  static const live = '7a1e0002-5c3b-4f2a-9d1e-6b8c4e2f9a10';
  static const config = '7a1e0003-5c3b-4f2a-9d1e-6b8c4e2f9a10';
  static const limits = '7a1e0004-5c3b-4f2a-9d1e-6b8c4e2f9a10';
  static const command = '7a1e0005-5c3b-4f2a-9d1e-6b8c4e2f9a10';
  static const result = '7a1e0006-5c3b-4f2a-9d1e-6b8c4e2f9a10';
}

enum NoiseLevel { quiet, moderate, loud }

extension NoiseLevelText on NoiseLevel {
  String get label => switch (this) {
        NoiseLevel.quiet => 'QUIET',
        NoiseLevel.moderate => 'MODERATE',
        NoiseLevel.loud => 'LOUD',
      };
}

enum NoiseCommand {
  silence(1),
  resetStats(2),
  testBeep(3),
  learnQuiet(4);

  const NoiseCommand(this.code);
  final int code;
}

/// One live status notification (17 bytes, little-endian, version 1).
class LivePacket {
  static const version = 1;
  static const size = 17;
  static const noAlert = 0xFFFF;

  final NoiseLevel level;
  final bool running;
  final bool micOk;
  final bool hasReading;
  final bool beeping;
  final bool silenced;
  final bool hasAlerted;
  final int moderateDb;
  final int loudDb;
  final double currentDb;
  final double smoothedDb;
  final double peakDb;
  final double averageDb;
  final int alertCount;

  /// Seconds since the last Loud alert, or null when there has been none.
  final int? secondsSinceAlert;

  /// Quiet-room learn: 0 idle, 1 listening, 2 done, 3 failed (0 on older
  /// firmware that sends only 17 bytes).
  final int learnState;
  final int learnSecondsLeft;
  bool get learning => learnState == 1;

  const LivePacket({
    required this.level,
    required this.running,
    required this.micOk,
    required this.hasReading,
    required this.beeping,
    required this.silenced,
    required this.hasAlerted,
    required this.moderateDb,
    required this.loudDb,
    required this.currentDb,
    required this.smoothedDb,
    required this.peakDb,
    required this.averageDb,
    required this.alertCount,
    required this.secondsSinceAlert,
    this.learnState = 0,
    this.learnSecondsLeft = 0,
  });

  /// Returns null for a short packet or an unknown version.
  static LivePacket? decode(List<int> bytes) {
    if (bytes.length < size || bytes[0] != version) return null;
    final data = ByteData.sublistView(Uint8List.fromList(bytes));
    final levelIndex = data.getUint8(1);
    final flags = data.getUint8(2);
    double tenths(int offset) => data.getInt16(offset, Endian.little) / 10.0;
    final since = data.getUint16(15, Endian.little);
    return LivePacket(
      level: levelIndex < NoiseLevel.values.length
          ? NoiseLevel.values[levelIndex]
          : NoiseLevel.quiet,
      running: flags & 0x01 != 0,
      micOk: flags & 0x02 != 0,
      hasReading: flags & 0x04 != 0,
      beeping: flags & 0x08 != 0,
      silenced: flags & 0x10 != 0,
      hasAlerted: flags & 0x20 != 0,
      moderateDb: data.getUint8(3),
      loudDb: data.getUint8(4),
      currentDb: tenths(5),
      smoothedDb: tenths(7),
      peakDb: tenths(9),
      averageDb: tenths(11),
      alertCount: data.getUint16(13, Endian.little),
      secondsSinceAlert: since == noAlert ? null : since,
      learnState: bytes.length >= 19 ? data.getUint8(17) : 0,
      learnSecondsLeft: bytes.length >= 19 ? data.getUint8(18) : 0,
    );
  }
}

/// All noise settings; the same JSON fields as the web portal's /api/noise.
class NoiseConfig {
  String mode; // "always-on" or "periodic"
  int moderateDb;
  int loudDb;
  int sustainSec;
  int cooldownSec;
  bool beepEnabled;
  int beepVolume;
  int calibrationDb;
  int periodicMinutes;
  int periodicSampleSec;
  int refreshSec;
  String loudMessage;

  NoiseConfig({
    required this.mode,
    required this.moderateDb,
    required this.loudDb,
    required this.sustainSec,
    required this.cooldownSec,
    required this.beepEnabled,
    required this.beepVolume,
    required this.calibrationDb,
    required this.periodicMinutes,
    required this.periodicSampleSec,
    required this.refreshSec,
    required this.loudMessage,
  });

  factory NoiseConfig.fromJson(Map<String, dynamic> j) => NoiseConfig(
        mode: j['mode'] as String? ?? 'always-on',
        moderateDb: (j['moderateDb'] as num?)?.toInt() ?? 34,
        loudDb: (j['loudDb'] as num?)?.toInt() ?? 37,
        sustainSec: (j['sustainSec'] as num?)?.toInt() ?? 3,
        cooldownSec: (j['cooldownSec'] as num?)?.toInt() ?? 30,
        beepEnabled: j['beepEnabled'] as bool? ?? true,
        beepVolume: (j['beepVolume'] as num?)?.toInt() ?? 60,
        calibrationDb: (j['calibrationDb'] as num?)?.toInt() ?? 100,
        periodicMinutes: (j['periodicMinutes'] as num?)?.toInt() ?? 5,
        periodicSampleSec: (j['periodicSampleSec'] as num?)?.toInt() ?? 10,
        refreshSec: (j['refreshSec'] as num?)?.toInt() ?? 60,
        loudMessage: j['loudMessage'] as String? ?? '',
      );

  Map<String, dynamic> toJson() => {
        'mode': mode,
        'moderateDb': moderateDb,
        'loudDb': loudDb,
        'sustainSec': sustainSec,
        'cooldownSec': cooldownSec,
        'beepEnabled': beepEnabled,
        'beepVolume': beepVolume,
        'calibrationDb': calibrationDb,
        'periodicMinutes': periodicMinutes,
        'periodicSampleSec': periodicSampleSec,
        'refreshSec': refreshSec,
        'loudMessage': loudMessage,
      };

  NoiseConfig copy() => NoiseConfig.fromJson(toJson());
}

/// Allowed ranges, read from the device so the app never drifts from the
/// firmware's validation.
class NoiseLimits {
  final int dbMin, dbMax;
  final int sustainMax, cooldownMax;
  final int calibrationMin, calibrationMax;
  final int periodicMinutesMax;
  final int sampleSecMin, sampleSecMax;
  final int refreshSecMin, refreshSecMax;
  final int messageMax;

  const NoiseLimits({
    this.dbMin = 30,
    this.dbMax = 120,
    this.sustainMax = 60,
    this.cooldownMax = 3600,
    this.calibrationMin = 40,
    this.calibrationMax = 160,
    this.periodicMinutesMax = 120,
    this.sampleSecMin = 3,
    this.sampleSecMax = 60,
    this.refreshSecMin = 60,
    this.refreshSecMax = 300,
    this.messageMax = 32,
  });

  factory NoiseLimits.fromJson(Map<String, dynamic> j) {
    const d = NoiseLimits();
    int v(String k, int fallback) => (j[k] as num?)?.toInt() ?? fallback;
    return NoiseLimits(
      dbMin: v('dbMin', d.dbMin),
      dbMax: v('dbMax', d.dbMax),
      sustainMax: v('sustainMax', d.sustainMax),
      cooldownMax: v('cooldownMax', d.cooldownMax),
      calibrationMin: v('calibrationMin', d.calibrationMin),
      calibrationMax: v('calibrationMax', d.calibrationMax),
      periodicMinutesMax: v('periodicMinutesMax', d.periodicMinutesMax),
      sampleSecMin: v('sampleSecMin', d.sampleSecMin),
      sampleSecMax: v('sampleSecMax', d.sampleSecMax),
      refreshSecMin: v('refreshSecMin', d.refreshSecMin),
      refreshSecMax: v('refreshSecMax', d.refreshSecMax),
      messageMax: v('messageMax', d.messageMax),
    );
  }

  /// Returns a user-facing problem with [c], or null when it is valid.
  String? validate(NoiseConfig c) {
    String? range(String name, int value, int lo, int hi) =>
        value < lo || value > hi ? '$name must be from $lo to $hi' : null;
    return range('Moderate threshold', c.moderateDb, dbMin, dbMax - 1) ??
        range('Loud threshold', c.loudDb, dbMin + 1, dbMax) ??
        (c.loudDb <= c.moderateDb
            ? 'Loud threshold must be higher than the Moderate threshold'
            : null) ??
        range('Sustain', c.sustainSec, 0, sustainMax) ??
        range('Cooldown', c.cooldownSec, 0, cooldownMax) ??
        range('Beep volume', c.beepVolume, 0, 100) ??
        range('Calibration', c.calibrationDb, calibrationMin, calibrationMax) ??
        range('Display refresh', c.refreshSec, refreshSecMin, refreshSecMax) ??
        range('Sample every', c.periodicMinutes, 1, periodicMinutesMax) ??
        range('Sample length', c.periodicSampleSec, sampleSecMin, sampleSecMax) ??
        (c.loudMessage.length > messageMax
            ? 'Loud message must be at most $messageMax characters'
            : null);
  }
}
