import 'dart:async';

import 'dart:convert';

import 'package:flutter/foundation.dart';
import 'package:flutter_blue_plus/flutter_blue_plus.dart';

import 'protocol.dart';

enum LinkState { connecting, connected, reconnecting, failed }

/// One connection to a dashboard. Reads need no pairing; writing settings
/// and commands bonds first (Android asks for the PIN shown on the device).
/// Reconnects on its own while the screen that owns it is open.
class NoiseDevice extends ChangeNotifier {
  NoiseDevice(this.device);

  final BluetoothDevice device;

  LinkState state = LinkState.connecting;
  String? error;
  LivePacket? live;
  NoiseConfig? config;
  NoiseLimits limits = const NoiseLimits();

  BluetoothCharacteristic? _live;
  BluetoothCharacteristic? _config;
  BluetoothCharacteristic? _limits;
  BluetoothCharacteristic? _command;
  BluetoothCharacteristic? _result;

  final _subs = <StreamSubscription<dynamic>>[];
  final _results = StreamController<Map<String, dynamic>>.broadcast();
  bool _disposed = false;
  bool _connecting = false;
  Timer? _retry;

  String get name =>
      device.advName.isNotEmpty ? device.advName : device.remoteId.str;

  Future<void> start() async {
    _subs.add(device.connectionState.listen((s) {
      if (s == BluetoothConnectionState.disconnected &&
          state == LinkState.connected) {
        _setState(LinkState.reconnecting);
        _scheduleRetry();
      }
    }));
    await _connect();
  }

  void _setState(LinkState s, [String? message]) {
    if (_disposed) return;
    state = s;
    error = message;
    notifyListeners();
  }

  void _scheduleRetry() {
    _retry?.cancel();
    _retry = Timer(const Duration(seconds: 3), _connect);
  }

  Future<void> _connect() async {
    if (_disposed || _connecting) return;
    _connecting = true;
    try {
      // Personal / hobby use under the FlutterBluePlus license. The MTU is
      // requested after connecting: on a busy shared radio the exchange can
      // take many seconds and must not count against the connect timeout.
      await device.connect(
          license: License.nonprofit,
          timeout: const Duration(seconds: 20),
          mtu: null);
      final services = await device.discoverServices(timeout: 30);
      final svc = services.firstWhere(
          (s) => s.uuid == Guid(NoiseUuids.service),
          orElse: () => throw StateError(
              'This device does not offer the noise service. Open the Noise Monitor page on the dashboard.'));
      BluetoothCharacteristic chr(String uuid) =>
          svc.characteristics.firstWhere((c) => c.uuid == Guid(uuid));
      _live = chr(NoiseUuids.live);
      _config = chr(NoiseUuids.config);
      _limits = chr(NoiseUuids.limits);
      _command = chr(NoiseUuids.command);
      _result = chr(NoiseUuids.result);

      // Per-connection listeners: cancelled on disconnect, re-added here.
      device.cancelWhenDisconnected(_live!.onValueReceived.listen(_onLive));
      device.cancelWhenDisconnected(
          _result!.onValueReceived.listen(_onResult));
      await _live!.setNotifyValue(true, timeout: 30);
      // Live data flows from here on: the link is up.
      _setState(LinkState.connected);
      await _result!.setNotifyValue(true, timeout: 30);
    } catch (e) {
      debugPrint('connect failed: $e');
      if (!_disposed) {
        // Drop a half-open link so the next attempt starts clean.
        try {
          await device.disconnect();
        } catch (_) {}
        final wasConnected = state != LinkState.connecting;
        _setState(wasConnected ? LinkState.reconnecting : LinkState.failed,
            _friendly(e));
        _scheduleRetry();
      }
      return;
    } finally {
      _connecting = false;
    }
    unawaited(_loadSettings());
  }

  /// MTU, limits and settings: nice to have for the Settings screen, never
  /// a reason to show the link as down. Retries quietly while connected.
  Future<void> _loadSettings() async {
    try {
      await device.requestMtu(512, timeout: 30);
    } catch (e) {
      debugPrint('MTU request failed (long reads still work): $e');
    }
    for (var attempt = 0; attempt < 5 && !_disposed && device.isConnected; attempt++) {
      try {
        limits = NoiseLimits.fromJson(_decodeJson(await _limits!.read(timeout: 30)));
        await refreshConfig();
        return;
      } catch (e) {
        debugPrint('settings load failed (attempt ${attempt + 1}): $e');
        await Future<void>.delayed(const Duration(seconds: 2));
      }
    }
  }

  void _onLive(List<int> bytes) {
    final packet = LivePacket.decode(bytes);
    if (packet == null || _disposed) return;
    live = packet;
    if (state != LinkState.connected && device.isConnected) {
      state = LinkState.connected;
      error = null;
    }
    notifyListeners();
  }

  void _onResult(List<int> bytes) {
    try {
      _results.add(_decodeJson(bytes));
    } catch (_) {/* partial or empty value */}
  }

  static Map<String, dynamic> _decodeJson(List<int> bytes) =>
      jsonDecode(utf8.decode(bytes)) as Map<String, dynamic>;

  Future<void> refreshConfig() async {
    config = NoiseConfig.fromJson(_decodeJson(await _config!.read(timeout: 30)));
    notifyListeners();
  }

  /// Bonds if needed. Android shows its pairing dialog; type the PIN shown
  /// on the dashboard's Noise page (also on the web portal's Noise tab).
  Future<void> _ensurePaired() async {
    final bond = await device.bondState.first;
    if (bond == BluetoothBondState.bonded) return;
    await device.createBond(timeout: 90);
  }

  /// Saves settings on the device. Throws with the device's message when
  /// it rejects them.
  Future<void> saveConfig(NoiseConfig c) async {
    final problem = limits.validate(c);
    if (problem != null) throw Exception(problem);
    await _ensurePaired();
    final reply = _nextResult('config');
    await _config!.write(utf8.encode(jsonEncode(c.toJson())),
        allowLongWrite: true);
    await reply;
    await refreshConfig();
  }

  Future<void> sendCommand(NoiseCommand command) async {
    await _ensurePaired();
    final reply = _nextResult(switch (command) {
      NoiseCommand.silence => 'silence',
      NoiseCommand.resetStats => 'reset',
      NoiseCommand.testBeep => 'test-beep',
      NoiseCommand.learnQuiet => 'learn-start',
    });
    await _command!.write([command.code]);
    await reply;
  }

  /// Listens to a quiet room for 30 s on the device, which then saves new
  /// Moderate/Loud thresholds. Returns the device's result
  /// (baselineDb, moderateDb, loudDb).
  Future<Map<String, dynamic>> learnQuietRoom() async {
    final done = _results.stream
        .firstWhere((m) => m['op'] == 'learn')
        .timeout(const Duration(seconds: 75),
            onTimeout: () => throw Exception('The device did not finish listening.'));
    await sendCommand(NoiseCommand.learnQuiet);
    final r = await done;
    if (r['ok'] != true) {
      throw Exception(r['error'] ?? 'Learning failed. Try again.');
    }
    await refreshConfig();
    return r;
  }

  Future<void> _nextResult(String op) async {
    final r = await _results.stream
        .firstWhere((m) => m['op'] == op)
        .timeout(const Duration(seconds: 10),
            onTimeout: () => throw Exception('The device did not answer.'));
    if (r['ok'] != true) {
      throw Exception(r['error'] ?? 'The device rejected the change.');
    }
  }

  static String _friendly(Object e) {
    final text = e.toString();
    if (text.contains('noise service')) {
      return 'Open the Noise Monitor page on the dashboard (always-on mode).';
    }
    return 'Cannot reach the dashboard. Retrying…';
  }

  @override
  void dispose() {
    _disposed = true;
    _retry?.cancel();
    for (final s in _subs) {
      s.cancel();
    }
    _results.close();
    device.disconnect();
    super.dispose();
  }
}

/// Turns a thrown error into one short sentence for a snackbar.
String errorText(Object e) {
  if (e is FlutterBluePlusException) {
    final d = e.description ?? '';
    if (d.contains('bond') || d.contains('auth') || e.code == 5) {
      return 'Pairing failed. Check the PIN on the dashboard and try again.';
    }
    return d.isEmpty ? 'Bluetooth error.' : d;
  }
  return e.toString().replaceFirst('Exception: ', '');
}
