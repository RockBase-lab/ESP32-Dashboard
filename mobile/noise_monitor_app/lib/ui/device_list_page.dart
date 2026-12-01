import 'dart:async';

import 'package:flutter/material.dart';
import 'package:flutter_blue_plus/flutter_blue_plus.dart';

import '../ble/protocol.dart';
import 'live_page.dart';

/// Scans for dashboards that are showing the Noise Monitor page.
class DeviceListPage extends StatefulWidget {
  const DeviceListPage({super.key});

  @override
  State<DeviceListPage> createState() => _DeviceListPageState();
}

class _DeviceListPageState extends State<DeviceListPage> {
  List<ScanResult> _results = [];
  bool _scanning = false;
  BluetoothAdapterState _adapter = BluetoothAdapterState.unknown;
  String? _error;
  late final StreamSubscription<List<ScanResult>> _resultsSub;
  late final StreamSubscription<bool> _scanningSub;
  late final StreamSubscription<BluetoothAdapterState> _adapterSub;

  @override
  void initState() {
    super.initState();
    _resultsSub = FlutterBluePlus.onScanResults.listen((r) {
      setState(() => _results = List.of(r)..sort((a, b) => b.rssi - a.rssi));
    });
    _scanningSub = FlutterBluePlus.isScanning.listen((s) {
      setState(() => _scanning = s);
    });
    _adapterSub = FlutterBluePlus.adapterState.listen((s) {
      setState(() => _adapter = s);
      if (s == BluetoothAdapterState.on && _results.isEmpty) _scan();
    });
  }

  @override
  void dispose() {
    _resultsSub.cancel();
    _scanningSub.cancel();
    _adapterSub.cancel();
    FlutterBluePlus.stopScan();
    super.dispose();
  }

  Future<void> _scan() async {
    setState(() {
      _error = null;
      _results = [];
    });
    try {
      await FlutterBluePlus.startScan(
        withServices: [Guid(NoiseUuids.service)],
        timeout: const Duration(seconds: 12),
      );
    } catch (e) {
      setState(() => _error = 'Could not scan: $e');
    }
  }

  Future<void> _open(ScanResult r) async {
    await FlutterBluePlus.stopScan();
    if (!mounted) return;
    await Navigator.of(context).push(
      MaterialPageRoute(builder: (_) => LivePage(device: r.device)),
    );
  }

  @override
  Widget build(BuildContext context) {
    final theme = Theme.of(context);
    Widget body;
    if (_adapter == BluetoothAdapterState.off) {
      body = _Message(
        icon: Icons.bluetooth_disabled,
        text: 'Bluetooth is off.',
        action: FilledButton(
          onPressed: () => FlutterBluePlus.turnOn(),
          child: const Text('Turn on Bluetooth'),
        ),
      );
    } else if (_error != null) {
      body = _Message(icon: Icons.error_outline, text: _error!);
    } else if (_results.isEmpty) {
      body = _Message(
        icon: _scanning ? Icons.bluetooth_searching : Icons.search_off,
        text: _scanning
            ? 'Looking for dashboards…'
            : 'No dashboards found.\n\nThe dashboard must be showing the Noise Monitor page in always-on mode, within about 10 m.',
      );
    } else {
      body = ListView.separated(
        itemCount: _results.length,
        separatorBuilder: (_, __) => const Divider(height: 1),
        itemBuilder: (_, i) {
          final r = _results[i];
          final name = r.advertisementData.advName.isNotEmpty
              ? r.advertisementData.advName
              : r.device.remoteId.str;
          return ListTile(
            leading: const Icon(Icons.graphic_eq),
            title: Text(name),
            subtitle: Text('Signal ${r.rssi} dBm'),
            trailing: const Icon(Icons.chevron_right),
            onTap: () => _open(r),
          );
        },
      );
    }

    return Scaffold(
      appBar: AppBar(
        title: const Text('Noise Monitor'),
        backgroundColor: theme.colorScheme.surfaceContainer,
      ),
      body: body,
      floatingActionButton: _adapter == BluetoothAdapterState.on
          ? FloatingActionButton.extended(
              onPressed: _scanning ? FlutterBluePlus.stopScan : _scan,
              icon: Icon(_scanning ? Icons.stop : Icons.refresh),
              label: Text(_scanning ? 'Stop' : 'Scan'),
            )
          : null,
    );
  }
}

class _Message extends StatelessWidget {
  const _Message({required this.icon, required this.text, this.action});

  final IconData icon;
  final String text;
  final Widget? action;

  @override
  Widget build(BuildContext context) {
    return Center(
      child: Padding(
        padding: const EdgeInsets.all(32),
        child: Column(
          mainAxisSize: MainAxisSize.min,
          children: [
            Icon(icon, size: 48, color: Theme.of(context).colorScheme.outline),
            const SizedBox(height: 16),
            Text(text, textAlign: TextAlign.center),
            if (action != null) ...[const SizedBox(height: 16), action!],
          ],
        ),
      ),
    );
  }
}
