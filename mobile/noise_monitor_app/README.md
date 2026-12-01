# Noise Monitor (Android)

This app shows the dashboard's noise level live over Bluetooth Low Energy and edits all the noise settings. It needs no Wi-Fi. It runs in the foreground only and has no background alerts.

## Install (sideload)

1. Build the app, or use a build you already have:
   ```sh
   cd mobile/noise_monitor_app
   flutter build apk --release
   ```
   The APK is written to `build/app/outputs/flutter-apk/app-release.apk`.
2. Install it with one of these methods:
   - With USB debugging on, run `adb install -r build/app/outputs/flutter-apk/app-release.apk`.
   - Or copy the APK to the phone, open it, and allow installs from that source when Android asks.

> The release build is signed with the Flutter debug key. That is fine for sideloading. Updating to a build signed with a different key requires uninstalling the app first.

## Use

1. On the dashboard, show the **Noise Monitor** page in **always-on** mode. Bluetooth is off in periodic (battery) mode and on other pages.
2. Open the app. It lists nearby dashboards named `NoiseMon-xxxxxx`. Tap one to see the live level, level, peak, average and alerts.
3. **Silence**, **Reset**, **Test** and **Settings → Save** pair the phone the first time. Android asks for a PIN. Type the 6-digit `BT PIN` shown at the bottom of the dashboard's Noise page, or on the web portal's Noise tab.
4. **Settings → Learn from a quiet room (30 s)** listens to the room and sets the Moderate and Loud thresholds just above its quiet level.
5. If the dashboard goes out of range or restarts, the app reconnects on its own while the live screen is open.

## Develop

```sh
flutter pub get
flutter analyze
flutter test        # packet decoder and settings validation
flutter run         # on a connected Android phone
```

The protocol is documented in [`docs/ble-protocol.md`](../../docs/ble-protocol.md).

## License note

The app uses [flutter_blue_plus](https://pub.dev/packages/flutter_blue_plus), which is free for personal, nonprofit and educational use. The app declares `License.nonprofit`. Commercial use or distribution by a for-profit organization requires a paid flutter_blue_plus license.
