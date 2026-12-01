import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

import '../ble/noise_device.dart';
import '../ble/protocol.dart';

/// Every noise setting the web portal's Noise tab has. Saving asks Android
/// to pair the first time (PIN shown on the dashboard).
class SettingsPage extends StatefulWidget {
  const SettingsPage({super.key, required this.noise});

  final NoiseDevice noise;

  @override
  State<SettingsPage> createState() => _SettingsPageState();
}

class _SettingsPageState extends State<SettingsPage> {
  late NoiseConfig _c;
  bool _saving = false;
  bool _learning = false;
  // Bumped after a quiet-room learn so the fields rebuild with new values.
  int _formGeneration = 0;
  final _formKey = GlobalKey<FormState>();

  NoiseLimits get _l => widget.noise.limits;

  @override
  void initState() {
    super.initState();
    _c = widget.noise.config!.copy();
  }

  Future<void> _save() async {
    if (!_formKey.currentState!.validate()) return;
    _formKey.currentState!.save();
    final problem = _l.validate(_c);
    final messenger = ScaffoldMessenger.of(context);
    if (problem != null) {
      messenger.showSnackBar(SnackBar(content: Text(problem)));
      return;
    }
    final leavingLive = _c.mode == 'periodic' &&
        widget.noise.config?.mode != 'periodic';
    if (leavingLive && !await _confirmPeriodic()) return;

    setState(() => _saving = true);
    try {
      await widget.noise.saveConfig(_c);
      messenger.showSnackBar(const SnackBar(content: Text('Settings saved')));
      if (mounted) Navigator.of(context).pop();
    } catch (e) {
      messenger.showSnackBar(SnackBar(content: Text(errorText(e))));
    } finally {
      if (mounted) setState(() => _saving = false);
    }
  }

  Future<void> _learn() async {
    final messenger = ScaffoldMessenger.of(context);
    setState(() => _learning = true);
    try {
      final r = await widget.noise.learnQuietRoom();
      if (!mounted) return;
      setState(() {
        // Keep other unsaved edits; take the learned thresholds.
        _c.moderateDb = (r['moderateDb'] as num).toInt();
        _c.loudDb = (r['loudDb'] as num).toInt();
        _formGeneration++;
      });
      messenger.showSnackBar(SnackBar(
          content: Text('Quiet level ${(r['baselineDb'] as num).round()} dB: '
              'Moderate ${_c.moderateDb} dB, Loud ${_c.loudDb} dB (saved)')));
    } catch (e) {
      messenger.showSnackBar(SnackBar(content: Text(errorText(e))));
    } finally {
      if (mounted) setState(() => _learning = false);
    }
  }

  Future<bool> _confirmPeriodic() async {
    final ok = await showDialog<bool>(
      context: context,
      builder: (context) => AlertDialog(
        title: const Text('Switch to periodic mode?'),
        content: const Text(
            'The dashboard will stop live monitoring and sleep between samples. '
            'Bluetooth turns off, so this app will disconnect. Switch back from '
            'the web portal.'),
        actions: [
          TextButton(
              onPressed: () => Navigator.pop(context, false),
              child: const Text('Cancel')),
          FilledButton(
              onPressed: () => Navigator.pop(context, true),
              child: const Text('Switch')),
        ],
      ),
    );
    return ok ?? false;
  }

  @override
  Widget build(BuildContext context) {
    final periodic = _c.mode == 'periodic';
    return Scaffold(
      appBar: AppBar(title: const Text('Noise settings')),
      body: Form(
        key: _formKey,
        child: ListView(
          padding: const EdgeInsets.fromLTRB(16, 8, 16, 96),
          children: [
            const _Section('Thresholds'),
            ListenableBuilder(
              listenable: widget.noise,
              builder: (context, _) {
                final live = widget.noise.live;
                final listening = _learning && (live?.learning ?? false);
                return Padding(
                  padding: const EdgeInsets.only(top: 4, bottom: 4),
                  child: Column(
                    crossAxisAlignment: CrossAxisAlignment.stretch,
                    children: [
                      OutlinedButton.icon(
                        onPressed: _learning || _saving ? null : _learn,
                        icon: _learning
                            ? const SizedBox(
                                width: 18,
                                height: 18,
                                child: CircularProgressIndicator(strokeWidth: 2))
                            : const Icon(Icons.hearing),
                        label: Text(listening
                            ? 'Listening… ${live!.learnSecondsLeft} s left'
                            : _learning
                                ? 'Starting…'
                                : 'Learn from a quiet room (30 s)'),
                      ),
                      const SizedBox(height: 4),
                      Text(
                        'Keep the room as quiet as it normally is. The dashboard '
                        'listens for 30 s, then sets Moderate 2 dB above the quiet '
                        'level and Loud 4 dB above that, and saves them.',
                        style: Theme.of(context).textTheme.bodySmall,
                      ),
                    ],
                  ),
                );
              },
            ),
            _NumberField(
              key: ValueKey('moderate-$_formGeneration'),
              label: 'Moderate from',
              unit: 'dB',
              help: 'At or above this reading the level is MODERATE and slow beeps start',
              value: _c.moderateDb,
              min: _l.dbMin,
              max: _l.dbMax - 1,
              onSaved: (v) => _c.moderateDb = v,
            ),
            _NumberField(
              key: ValueKey('loud-$_formGeneration'),
              label: 'Loud from',
              unit: 'dB',
              help: 'At or above this reading the level is LOUD and the alert fires',
              value: _c.loudDb,
              min: _l.dbMin + 1,
              max: _l.dbMax,
              onSaved: (v) => _c.loudDb = v,
            ),
            TextFormField(
              initialValue: _c.loudMessage,
              decoration: InputDecoration(
                labelText: 'Message shown when Loud',
                helperText: 'Printable characters only, up to ${_l.messageMax}',
              ),
              maxLength: _l.messageMax,
              inputFormatters: [
                FilteringTextInputFormatter.allow(RegExp(r'[\x20-\x7E]')),
              ],
              onSaved: (v) => _c.loudMessage = v ?? '',
            ),
            _NumberField(
              label: 'Sustain',
              unit: 's',
              help: 'How long a level must hold before it counts',
              value: _c.sustainSec,
              min: 0,
              max: _l.sustainMax,
              onSaved: (v) => _c.sustainSec = v,
            ),
            _NumberField(
              label: 'Alert cooldown',
              unit: 's',
              help: 'Minimum time between counted Loud alerts. Does not affect the beeping.',
              value: _c.cooldownSec,
              min: 0,
              max: _l.cooldownMax,
              onSaved: (v) => _c.cooldownSec = v,
            ),
            const _Section('Warning beeps'),
            SwitchListTile(
              contentPadding: EdgeInsets.zero,
              title: const Text('Beep while Moderate or Loud'),
              subtitle: const Text('Slow at Moderate, faster as it gets louder'),
              value: _c.beepEnabled,
              onChanged: (v) => setState(() => _c.beepEnabled = v),
            ),
            _SliderField(
              label: 'Volume',
              unit: '%',
              value: _c.beepVolume,
              min: 0,
              max: 100,
              enabled: _c.beepEnabled,
              onChanged: (v) => setState(() => _c.beepVolume = v),
            ),
            const _Section('Mode'),
            DropdownButtonFormField<String>(
              value: _c.mode,
              decoration: const InputDecoration(labelText: 'Mode'),
              items: const [
                DropdownMenuItem(
                    value: 'always-on', child: Text('Always-on (USB power)')),
                DropdownMenuItem(
                    value: 'periodic', child: Text('Periodic (battery)')),
              ],
              onChanged: (v) => setState(() => _c.mode = v ?? _c.mode),
            ),
            if (!periodic)
              _NumberField(
                label: 'Display refresh',
                unit: 's',
                help:
                    'Refresh while the level stays the same. Level changes refresh right away.',
                value: _c.refreshSec,
                min: _l.refreshSecMin,
                max: _l.refreshSecMax,
                onSaved: (v) => _c.refreshSec = v,
              ),
            if (periodic) ...[
              _NumberField(
                label: 'Sample every',
                unit: 'min',
                value: _c.periodicMinutes,
                min: 1,
                max: _l.periodicMinutesMax,
                onSaved: (v) => _c.periodicMinutes = v,
              ),
              _NumberField(
                label: 'Sample length',
                unit: 's',
                value: _c.periodicSampleSec,
                min: _l.sampleSecMin,
                max: _l.sampleSecMax,
                onSaved: (v) => _c.periodicSampleSec = v,
              ),
            ],
            const _Section('Calibration'),
            _NumberField(
              label: 'Calibration offset',
              unit: 'dB',
              help: 'dB SPL = microphone dBFS + this. Match a reference sound meter.',
              value: _c.calibrationDb,
              min: _l.calibrationMin,
              max: _l.calibrationMax,
              onSaved: (v) => _c.calibrationDb = v,
            ),
          ],
        ),
      ),
      floatingActionButton: FloatingActionButton.extended(
        onPressed: _saving ? null : _save,
        icon: _saving
            ? const SizedBox(
                width: 20,
                height: 20,
                child: CircularProgressIndicator(strokeWidth: 2))
            : const Icon(Icons.save),
        label: const Text('Save'),
      ),
    );
  }
}

class _Section extends StatelessWidget {
  const _Section(this.title);

  final String title;

  @override
  Widget build(BuildContext context) {
    return Padding(
      padding: const EdgeInsets.only(top: 24, bottom: 4),
      child: Text(title,
          style: Theme.of(context)
              .textTheme
              .titleSmall
              ?.copyWith(color: Theme.of(context).colorScheme.primary)),
    );
  }
}

class _SliderField extends StatelessWidget {
  const _SliderField({
    required this.label,
    required this.unit,
    required this.value,
    required this.min,
    required this.max,
    required this.onChanged,
    this.enabled = true,
  });

  final String label;
  final String unit;
  final int value;
  final int min;
  final int max;
  final bool enabled;
  final ValueChanged<int> onChanged;

  @override
  Widget build(BuildContext context) {
    final v = value.clamp(min, max);
    return Padding(
      padding: const EdgeInsets.only(top: 8),
      child: Row(
        children: [
          SizedBox(width: 110, child: Text(label)),
          Expanded(
            child: Slider(
              value: v.toDouble(),
              min: min.toDouble(),
              max: max.toDouble(),
              divisions: max - min,
              label: '$v $unit',
              onChanged: enabled ? (d) => onChanged(d.round()) : null,
            ),
          ),
          SizedBox(
              width: 56,
              child: Text('$v $unit', textAlign: TextAlign.end)),
        ],
      ),
    );
  }
}

class _NumberField extends StatelessWidget {
  const _NumberField({
    super.key,
    required this.label,
    required this.unit,
    required this.value,
    required this.min,
    required this.max,
    required this.onSaved,
    this.help,
  });

  final String label;
  final String unit;
  final String? help;
  final int value;
  final int min;
  final int max;
  final ValueChanged<int> onSaved;

  @override
  Widget build(BuildContext context) {
    return Padding(
      padding: const EdgeInsets.only(top: 12),
      child: TextFormField(
        initialValue: '$value',
        keyboardType: TextInputType.number,
        inputFormatters: [FilteringTextInputFormatter.digitsOnly],
        decoration: InputDecoration(
          labelText: '$label ($min–$max $unit)',
          suffixText: unit,
          helperText: help,
          helperMaxLines: 2,
        ),
        validator: (text) {
          final v = int.tryParse(text ?? '');
          if (v == null || v < min || v > max) {
            return 'Enter $min to $max';
          }
          return null;
        },
        onSaved: (text) => onSaved(int.parse(text!)),
      ),
    );
  }
}
