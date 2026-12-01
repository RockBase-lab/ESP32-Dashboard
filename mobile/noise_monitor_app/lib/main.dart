import 'package:flutter/material.dart';

import 'ui/device_list_page.dart';

void main() {
  runApp(const NoiseMonitorApp());
}

class NoiseMonitorApp extends StatelessWidget {
  const NoiseMonitorApp({super.key});

  @override
  Widget build(BuildContext context) {
    const seed = Color(0xFF2E6B5E);
    return MaterialApp(
      title: 'Noise Monitor',
      theme: ThemeData(
        colorScheme: ColorScheme.fromSeed(seedColor: seed),
        useMaterial3: true,
      ),
      darkTheme: ThemeData(
        colorScheme:
            ColorScheme.fromSeed(seedColor: seed, brightness: Brightness.dark),
        useMaterial3: true,
      ),
      home: const DeviceListPage(),
    );
  }
}
