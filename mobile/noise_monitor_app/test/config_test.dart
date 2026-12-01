import 'package:flutter_test/flutter_test.dart';
import 'package:noise_monitor_app/ble/protocol.dart';

NoiseConfig sample() => NoiseConfig.fromJson({
      'mode': 'always-on',
      'moderateDb': 39,
      'loudDb': 47,
      'sustainSec': 3,
      'cooldownSec': 30,
      'beepEnabled': true,
      'beepVolume': 60,
      'calibrationDb': 100,
      'periodicMinutes': 5,
      'periodicSampleSec': 10,
      'refreshSec': 60,
      'loudMessage': 'PLEASE KEEP IT DOWN',
    });

void main() {
  const limits = NoiseLimits();

  test('round-trips all twelve fields', () {
    final json = sample().toJson();
    expect(json.length, 12);
    expect(NoiseConfig.fromJson(json).toJson(), json);
  });

  test('valid config passes', () {
    expect(limits.validate(sample()), isNull);
  });

  test('loud must be above moderate', () {
    final c = sample()..loudDb = 39;
    expect(limits.validate(c), contains('higher'));
  });

  test('refresh is limited to 60-300 s', () {
    expect(limits.validate(sample()..refreshSec = 30), contains('Display refresh'));
    expect(limits.validate(sample()..refreshSec = 301), contains('Display refresh'));
    expect(limits.validate(sample()..refreshSec = 300), isNull);
  });

  test('message length is limited', () {
    final c = sample()..loudMessage = 'X' * 33;
    expect(limits.validate(c), contains('at most 32'));
  });

  test('limits come from the device JSON', () {
    final l = NoiseLimits.fromJson({'refreshSecMin': 60, 'refreshSecMax': 600});
    expect(l.validate(sample()..refreshSec = 500), isNull);
    expect(l.dbMin, 30); // missing keys keep defaults
  });
}
