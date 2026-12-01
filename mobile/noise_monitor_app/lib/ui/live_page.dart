import 'package:flutter/material.dart';
import 'package:flutter_blue_plus/flutter_blue_plus.dart';

import '../ble/noise_device.dart';
import '../ble/protocol.dart';
import 'settings_page.dart';

Color levelColor(NoiseLevel level) => switch (level) {
      NoiseLevel.quiet => const Color(0xFF2E7D32),
      NoiseLevel.moderate => const Color(0xFFF9A825),
      NoiseLevel.loud => const Color(0xFFC62828),
    };

/// Live level from the dashboard, about once per second.
class LivePage extends StatefulWidget {
  const LivePage({super.key, required this.device});

  final BluetoothDevice device;

  @override
  State<LivePage> createState() => _LivePageState();
}

class _LivePageState extends State<LivePage> {
  late final NoiseDevice _noise;
  bool _busy = false;

  @override
  void initState() {
    super.initState();
    _noise = NoiseDevice(widget.device)..start();
  }

  @override
  void dispose() {
    _noise.dispose();
    super.dispose();
  }

  static final _compact = ButtonStyle(
    padding: WidgetStateProperty.all(const EdgeInsets.symmetric(horizontal: 10)),
  );

  Future<void> _learn() async {
    setState(() => _busy = true);
    final messenger = ScaffoldMessenger.of(context);
    try {
      final r = await _noise.learnQuietRoom();
      messenger.showSnackBar(SnackBar(
          content: Text('Quiet level ${(r['baselineDb'] as num).round()} dB: '
              'Moderate ${r['moderateDb']} dB, Loud ${r['loudDb']} dB (saved)')));
    } catch (e) {
      messenger.showSnackBar(SnackBar(content: Text(errorText(e))));
    } finally {
      if (mounted) setState(() => _busy = false);
    }
  }

  Future<void> _run(String done, Future<void> Function() action) async {
    setState(() => _busy = true);
    final messenger = ScaffoldMessenger.of(context);
    try {
      await action();
      messenger.showSnackBar(SnackBar(content: Text(done)));
    } catch (e) {
      messenger.showSnackBar(SnackBar(content: Text(errorText(e))));
    } finally {
      if (mounted) setState(() => _busy = false);
    }
  }

  @override
  Widget build(BuildContext context) {
    return ListenableBuilder(
      listenable: _noise,
      builder: (context, _) {
        final live = _noise.live;
        final connected = _noise.state == LinkState.connected;
        return Scaffold(
          appBar: AppBar(
            title: Text(_noise.name),
            actions: [
              IconButton(
                tooltip: 'Settings',
                icon: const Icon(Icons.tune),
                onPressed: connected && _noise.config != null
                    ? () => Navigator.of(context).push(MaterialPageRoute(
                        builder: (_) => SettingsPage(noise: _noise)))
                    : null,
              ),
            ],
          ),
          body: Column(
            children: [
              if (!connected) _LinkBanner(noise: _noise),
              Expanded(
                child: live == null
                    ? const Center(child: CircularProgressIndicator())
                    : _LiveView(
                        live: live,
                        learnButton: _LearnButton(
                          live: live,
                          enabled: connected && !_busy,
                          onPressed: _learn,
                        ),
                      ),
              ),
              if (live != null)
                SafeArea(
                  top: false,
                  child: Padding(
                    padding: const EdgeInsets.fromLTRB(16, 8, 16, 16),
                    child: Row(
                      children: [
                        Expanded(
                          child: FilledButton.icon(
                            style: _compact,
                            onPressed: connected && !_busy && live.beeping
                                ? () => _run('Beeps silenced until the room is quiet',
                                    () => _noise.sendCommand(NoiseCommand.silence))
                                : null,
                            icon: const Icon(Icons.volume_off),
                            label: const Text('Silence'),
                          ),
                        ),
                        const SizedBox(width: 8),
                        Expanded(
                          child: OutlinedButton.icon(
                            style: _compact,
                            onPressed: connected && !_busy
                                ? () => _run('Statistics reset',
                                    () => _noise.sendCommand(NoiseCommand.resetStats))
                                : null,
                            icon: const Icon(Icons.restart_alt),
                            label: const Text('Reset'),
                          ),
                        ),
                        const SizedBox(width: 8),
                        Expanded(
                          child: OutlinedButton.icon(
                            style: _compact,
                            onPressed: connected && !_busy
                                ? () => _run('Test beep sent',
                                    () => _noise.sendCommand(NoiseCommand.testBeep))
                                : null,
                            icon: const Icon(Icons.campaign_outlined),
                            label: const Text('Test'),
                          ),
                        ),
                      ],
                    ),
                  ),
                ),
            ],
          ),
        );
      },
    );
  }
}

class _LinkBanner extends StatelessWidget {
  const _LinkBanner({required this.noise});

  final NoiseDevice noise;

  @override
  Widget build(BuildContext context) {
    final scheme = Theme.of(context).colorScheme;
    final text = switch (noise.state) {
      LinkState.connecting => 'Connecting…',
      LinkState.reconnecting => noise.error ?? 'Connection lost. Reconnecting…',
      LinkState.failed => noise.error ?? 'Could not connect. Retrying…',
      LinkState.connected => '',
    };
    return MaterialBanner(
      backgroundColor: scheme.secondaryContainer,
      content: Text(text),
      leading: const SizedBox(
          width: 20, height: 20, child: CircularProgressIndicator(strokeWidth: 2)),
      actions: const [SizedBox.shrink()],
    );
  }
}

class _LiveView extends StatelessWidget {
  const _LiveView({required this.live, required this.learnButton});

  final LivePacket live;
  final Widget learnButton;

  @override
  Widget build(BuildContext context) {
    final theme = Theme.of(context);
    if (!live.micOk) {
      return const Center(
        child: Padding(
          padding: EdgeInsets.all(32),
          child: Text('The dashboard has no working microphone.',
              textAlign: TextAlign.center),
        ),
      );
    }
    final color = levelColor(live.level);
    final db = live.hasReading ? live.smoothedDb.round().toString() : '--';
    return ListView(
      padding: const EdgeInsets.all(16),
      children: [
        Card(
          color: Color.alphaBlend(
              color.withValues(alpha: 0.10), theme.colorScheme.surfaceContainerLowest),
          child: Padding(
            padding: const EdgeInsets.symmetric(vertical: 24, horizontal: 16),
            child: Column(
              children: [
                Row(
                  mainAxisAlignment: MainAxisAlignment.center,
                  crossAxisAlignment: CrossAxisAlignment.baseline,
                  textBaseline: TextBaseline.alphabetic,
                  children: [
                    Text(db,
                        style: theme.textTheme.displayLarge?.copyWith(
                            fontSize: 96,
                            fontWeight: FontWeight.w600,
                            color: color,
                            fontFeatures: const [FontFeature.tabularFigures()])),
                    const SizedBox(width: 8),
                    Text('dB', style: theme.textTheme.headlineSmall),
                  ],
                ),
                const SizedBox(height: 8),
                Container(
                  padding:
                      const EdgeInsets.symmetric(horizontal: 16, vertical: 6),
                  decoration: BoxDecoration(
                      color: color, borderRadius: BorderRadius.circular(20)),
                  child: Text(live.level.label,
                      style: theme.textTheme.titleMedium?.copyWith(
                          color: Colors.white, fontWeight: FontWeight.bold)),
                ),
                const SizedBox(height: 12),
                _BeepState(live: live),
              ],
            ),
          ),
        ),
        const SizedBox(height: 16),
        _Meter(live: live),
        const SizedBox(height: 16),
        Row(
          children: [
            _Stat(label: 'Peak', value: live.hasReading ? '${live.peakDb.round()} dB' : '--'),
            _Stat(label: 'Average', value: live.hasReading ? '${live.averageDb.round()} dB' : '--'),
            _Stat(label: 'Loud alerts', value: '${live.alertCount}'),
          ],
        ),
        const SizedBox(height: 8),
        Text(
          live.secondsSinceAlert == null
              ? 'No alerts yet'
              : 'Last alert ${_ago(live.secondsSinceAlert!)}',
          textAlign: TextAlign.center,
          style: theme.textTheme.bodyMedium,
        ),
        const SizedBox(height: 24),
        learnButton,
      ],
    );
  }

  static String _ago(int sec) {
    if (sec < 60) return '$sec s ago';
    if (sec < 3600) return '${sec ~/ 60} min ago';
    return '${sec ~/ 3600} h ago';
  }
}

class _BeepState extends StatelessWidget {
  const _BeepState({required this.live});

  final LivePacket live;

  @override
  Widget build(BuildContext context) {
    final (IconData icon, String text) = live.beeping
        ? (Icons.notifications_active, 'Beeping')
        : live.silenced
            ? (Icons.notifications_off, 'Silenced until quiet')
            : (Icons.notifications_none, 'No warning');
    return Row(
      mainAxisAlignment: MainAxisAlignment.center,
      children: [Icon(icon, size: 18), const SizedBox(width: 6), Text(text)],
    );
  }
}

/// Horizontal bar with the Moderate and Loud thresholds marked.
class _Meter extends StatelessWidget {
  const _Meter({required this.live});

  final LivePacket live;

  @override
  Widget build(BuildContext context) {
    final minDb = (live.moderateDb - 20).clamp(0, 200).toDouble();
    final maxDb = (live.loudDb + 20).toDouble();
    double pos(num db) => ((db - minDb) / (maxDb - minDb)).clamp(0.0, 1.0);
    final value = live.hasReading ? pos(live.smoothedDb) : 0.0;
    final outline = Theme.of(context).colorScheme.outline;
    final labelStyle = Theme.of(context).textTheme.labelSmall;
    return LayoutBuilder(builder: (context, box) {
      final w = box.maxWidth;
      return SizedBox(
        height: 52,
        child: Stack(
          children: [
            Positioned(
              left: 0,
              right: 0,
              top: 0,
              height: 20,
              child: ClipRRect(
                borderRadius: BorderRadius.circular(10),
                child: LinearProgressIndicator(
                  value: value,
                  color: levelColor(live.level),
                  backgroundColor: outline.withValues(alpha: 0.2),
                ),
              ),
            ),
            // Moderate label ends at its marker, Loud label starts at its
            // marker, so close thresholds never overlap.
            for (final db in [live.moderateDb, live.loudDb])
              Positioned(
                left: w * pos(db) - 1,
                top: 0,
                width: 2,
                height: 26,
                child: ColoredBox(color: outline),
              ),
            Positioned(
              right: w - w * pos(live.moderateDb) + 4,
              top: 28,
              child: Text('Moderate ${live.moderateDb}', style: labelStyle),
            ),
            Positioned(
              left: w * pos(live.loudDb) + 4,
              top: 28,
              child: Text('Loud ${live.loudDb}', style: labelStyle),
            ),
          ],
        ),
      );
    });
  }
}

class _Stat extends StatelessWidget {
  const _Stat({required this.label, required this.value});

  final String label;
  final String value;

  @override
  Widget build(BuildContext context) {
    final theme = Theme.of(context);
    return Expanded(
      child: Card(
        child: Padding(
          padding: const EdgeInsets.symmetric(vertical: 12),
          child: Column(
            children: [
              Text(label, style: theme.textTheme.labelMedium),
              const SizedBox(height: 4),
              Text(value, style: theme.textTheme.titleLarge),
            ],
          ),
        ),
      ),
    );
  }
}

/// "Set thresholds from a quiet room": listens 30 s on the dashboard.
class _LearnButton extends StatelessWidget {
  const _LearnButton(
      {required this.live, required this.enabled, required this.onPressed});

  final LivePacket live;
  final bool enabled;
  final VoidCallback onPressed;

  @override
  Widget build(BuildContext context) {
    final listening = live.learning;
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        FilledButton.tonalIcon(
          onPressed: enabled && !listening ? onPressed : null,
          icon: listening
              ? const SizedBox(
                  width: 18,
                  height: 18,
                  child: CircularProgressIndicator(strokeWidth: 2))
              : const Icon(Icons.hearing),
          label: Text(listening
              ? 'Listening… ${live.learnSecondsLeft} s left'
              : 'Set thresholds from a quiet room'),
        ),
        const SizedBox(height: 6),
        Text(
          'Keep the room as quiet as it normally is. The dashboard listens for '
          '30 s, then sets Moderate 2 dB and Loud 6 dB above the quiet level.',
          textAlign: TextAlign.center,
          style: Theme.of(context).textTheme.bodySmall,
        ),
      ],
    );
  }
}

