package com.robopet.app;

import android.Manifest;
import android.annotation.SuppressLint;
import android.app.Activity;
import android.bluetooth.BluetoothAdapter;
import android.bluetooth.BluetoothDevice;
import android.bluetooth.BluetoothGatt;
import android.bluetooth.BluetoothGattCallback;
import android.bluetooth.BluetoothGattCharacteristic;
import android.bluetooth.BluetoothGattDescriptor;
import android.bluetooth.BluetoothGattService;
import android.bluetooth.BluetoothManager;
import android.bluetooth.BluetoothProfile;
import android.bluetooth.le.BluetoothLeScanner;
import android.bluetooth.le.ScanCallback;
import android.bluetooth.le.ScanResult;
import android.bluetooth.le.ScanSettings;
import android.content.Context;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.media.AudioAttributes;
import android.media.Ringtone;
import android.media.RingtoneManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.PowerManager;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.webkit.GeolocationPermissions;
import android.webkit.JavascriptInterface;
import android.webkit.WebChromeClient;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;

import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.UUID;
import java.util.concurrent.ConcurrentLinkedQueue;

public class MainActivity extends Activity {

    private static final UUID SERVICE_UUID = UUID.fromString("6e400001-b5a3-f393-e0a9-e50e24dcca9e");
    private static final UUID RX_CHAR_UUID = UUID.fromString("6e400003-b5a3-f393-e0a9-e50e24dcca9e");
    private static final UUID TX_CHAR_UUID = UUID.fromString("6e400004-b5a3-f393-e0a9-e50e24dcca9e");
    private static final UUID CCCD_UUID    = UUID.fromString("00002902-0000-1000-8000-00805f9b34fb");

    private WebView webView;
    private Handler mainHandler;
    private SharedPreferences appPrefs;

    private BluetoothAdapter btAdapter;
    private BluetoothLeScanner bleScanner;
    private BluetoothGatt bluetoothGatt;
    private BluetoothGattCharacteristic rxChar;
    private BluetoothGattCharacteristic txChar;

    private boolean autoConnectEnabled = true;
    private boolean isScanning = false;
    private boolean isConnected = false;
    private boolean intentionalDisconnect = false;

    private final ConcurrentLinkedQueue<byte[]> writeQueue = new ConcurrentLinkedQueue<>();
    private boolean isDraining = false;

    private PowerManager.WakeLock wakeLock;
    private Ringtone alarmRingtone;
    private Vibrator vibrator;

    @SuppressLint("SetJavaScriptEnabled")
    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        mainHandler = new Handler(Looper.getMainLooper());
        appPrefs = getSharedPreferences("robopet_native", MODE_PRIVATE);
        autoConnectEnabled = appPrefs.getBoolean("auto_connect", true);

        BluetoothManager bm = (BluetoothManager) getSystemService(Context.BLUETOOTH_SERVICE);
        if (bm != null) btAdapter = bm.getAdapter();
        vibrator = (Vibrator) getSystemService(Context.VIBRATOR_SERVICE);

        PowerManager pm = (PowerManager) getSystemService(Context.POWER_SERVICE);
        if (pm != null) {
            wakeLock = pm.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "RoboPet::BleKeepAlive");
        }

        webView = new WebView(this);
        setContentView(webView);

        WebSettings ws = webView.getSettings();
        ws.setJavaScriptEnabled(true);
        ws.setDomStorageEnabled(true);
        ws.setGeolocationEnabled(true);
        ws.setAllowFileAccess(true);
        ws.setMediaPlaybackRequiresUserGesture(false);

        webView.addJavascriptInterface(new NativeBridge(), "AndroidBridge");
        webView.setWebViewClient(new WebViewClient() {
            @Override
            public void onPageFinished(WebView view, String url) {
                super.onPageFinished(view, url);
                evalJs("if(window.onNativeReady) window.onNativeReady(" + autoConnectEnabled + "," + isConnected + ");");
            }
        });
        webView.setWebChromeClient(new WebChromeClient() {
            @Override
            public void onGeolocationPermissionsShowPrompt(String origin, GeolocationPermissions.Callback callback) {
                callback.invoke(origin, true, false);
            }
        });

        requestAllNeededPermissions();
        webView.loadUrl("file:///android_asset/index.html");
    }

    private void requestAllNeededPermissions() {
        List<String> perms = new ArrayList<>();
        if (Build.VERSION.SDK_INT >= 31) {
            if (checkSelfPermission(Manifest.permission.BLUETOOTH_SCAN) != PackageManager.PERMISSION_GRANTED)
                perms.add(Manifest.permission.BLUETOOTH_SCAN);
            if (checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT) != PackageManager.PERMISSION_GRANTED)
                perms.add(Manifest.permission.BLUETOOTH_CONNECT);
        }
        if (checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION) != PackageManager.PERMISSION_GRANTED)
            perms.add(Manifest.permission.ACCESS_FINE_LOCATION);

        if (!perms.isEmpty()) {
            requestPermissions(perms.toArray(new String[0]), 101);
        } else if (autoConnectEnabled) {
            mainHandler.postDelayed(this::startScan, 900);
        }
    }

    @Override
    public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] grantResults) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults);
        if (requestCode == 101 && autoConnectEnabled) {
            mainHandler.postDelayed(this::startScan, 500);
        }
    }

    @SuppressLint("MissingPermission")
    private void startScan() {
        if (btAdapter == null || !btAdapter.isEnabled() || isConnected || isScanning) return;
        if (Build.VERSION.SDK_INT >= 31 && checkSelfPermission(Manifest.permission.BLUETOOTH_SCAN) != PackageManager.PERMISSION_GRANTED) return;

        bleScanner = btAdapter.getBluetoothLeScanner();
        if (bleScanner == null) return;

        isScanning = true;
        evalJs("if(window.onNativeBleScanning) window.onNativeBleScanning();");

        ScanSettings settings = new ScanSettings.Builder()
                .setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY)
                .build();
        bleScanner.startScan(null, settings, scanCallback);

        mainHandler.postDelayed(() -> {
            if (isScanning) {
                stopScan();
                if (autoConnectEnabled && !isConnected) {
                    mainHandler.postDelayed(this::startScan, 4000);
                }
            }
        }, 12000);
    }

    @SuppressLint("MissingPermission")
    private void stopScan() {
        if (isScanning && bleScanner != null) {
            try { bleScanner.stopScan(scanCallback); } catch (Exception ignored) {}
        }
        isScanning = false;
    }

    private final ScanCallback scanCallback = new ScanCallback() {
        @SuppressLint("MissingPermission")
        @Override
        public void onScanResult(int callbackType, ScanResult result) {
            BluetoothDevice dev = result.getDevice();
            if (dev == null) return;
            String name = dev.getName();
            if (name != null && name.startsWith("RoboPet")) {
                stopScan();
                intentionalDisconnect = false;
                if (wakeLock != null && !wakeLock.isHeld()) wakeLock.acquire(12 * 60 * 60 * 1000L);
                bluetoothGatt = dev.connectGatt(MainActivity.this, false, gattCallback, BluetoothDevice.TRANSPORT_LE);
            }
        }
    };

    private final BluetoothGattCallback gattCallback = new BluetoothGattCallback() {
        @SuppressLint("MissingPermission")
        @Override
        public void onConnectionStateChange(BluetoothGatt gatt, int status, int newState) {
            if (newState == BluetoothProfile.STATE_CONNECTED) {
                isConnected = true;
                gatt.requestMtu(250);
            } else if (newState == BluetoothProfile.STATE_DISCONNECTED) {
                isConnected = false;
                rxChar = null;
                txChar = null;
                writeQueue.clear();
                try { gatt.close(); } catch (Exception ignored) {}
                bluetoothGatt = null;
                if (wakeLock != null && wakeLock.isHeld()) {
                    try { wakeLock.release(); } catch (Exception ignored) {}
                }
                evalJs("if(window.onNativeBleDisconnected) window.onNativeBleDisconnected(" + intentionalDisconnect + ");");
                if (autoConnectEnabled && !intentionalDisconnect) {
                    mainHandler.postDelayed(() -> startScan(), 3000);
                }
            }
        }

        @SuppressLint("MissingPermission")
        @Override
        public void onMtuChanged(BluetoothGatt gatt, int mtu, int status) {
            gatt.discoverServices();
        }

        @SuppressLint("MissingPermission")
        @Override
        public void onServicesDiscovered(BluetoothGatt gatt, int status) {
            BluetoothGattService svc = gatt.getService(SERVICE_UUID);
            if (svc != null) {
                rxChar = svc.getCharacteristic(RX_CHAR_UUID);
                txChar = svc.getCharacteristic(TX_CHAR_UUID);
                if (txChar != null) {
                    gatt.setCharacteristicNotification(txChar, true);
                    BluetoothGattDescriptor desc = txChar.getDescriptor(CCCD_UUID);
                    if (desc != null) {
                        desc.setValue(BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE);
                        gatt.writeDescriptor(desc);
                    }
                }
                String devName = gatt.getDevice() != null && gatt.getDevice().getName() != null
                        ? gatt.getDevice().getName() : "RoboPet Keychain";
                evalJs("if(window.onNativeBleConnected) window.onNativeBleConnected('" + devName + "');");
            }
        }

        @Override
        public void onCharacteristicChanged(BluetoothGatt gatt, BluetoothGattCharacteristic characteristic) {
            if (TX_CHAR_UUID.equals(characteristic.getUuid())) {
                byte[] val = characteristic.getValue();
                if (val != null) {
                    String msg = new String(val, StandardCharsets.UTF_8).replace("'", "\\'").replace("\n", "");
                    evalJs("if(window.onNativeBleData) window.onNativeBleData('" + msg + "');");
                }
            }
        }
    };

    @SuppressLint("MissingPermission")
    private void drainQueue() {
        if (isDraining || !isConnected || bluetoothGatt == null || rxChar == null) return;
        byte[] pkt = writeQueue.poll();
        if (pkt == null) return;
        isDraining = true;
        try {
            rxChar.setWriteType(BluetoothGattCharacteristic.WRITE_TYPE_NO_RESPONSE);
            rxChar.setValue(pkt);
            bluetoothGatt.writeCharacteristic(rxChar);
        } catch (Exception ignored) {}
        mainHandler.postDelayed(() -> {
            isDraining = false;
            if (!writeQueue.isEmpty()) drainQueue();
        }, 25);
    }

    private void evalJs(String script) {
        mainHandler.post(() -> {
            if (webView != null) webView.evaluateJavascript(script, null);
        });
    }

    public class NativeBridge {
        @JavascriptInterface
        public void sendBle(String cmd) {
            if (!isConnected || rxChar == null || cmd == null) return;
            writeQueue.offer(cmd.getBytes(StandardCharsets.UTF_8));
            mainHandler.post(MainActivity.this::drainQueue);
        }

        @JavascriptInterface
        public void connectNow() {
            intentionalDisconnect = false;
            mainHandler.post(MainActivity.this::startScan);
        }

        @SuppressLint("MissingPermission")
        @JavascriptInterface
        public void disconnectNow() {
            intentionalDisconnect = true;
            stopScan();
            if (bluetoothGatt != null) {
                try { bluetoothGatt.disconnect(); } catch (Exception ignored) {}
            }
        }

        @JavascriptInterface
        public void setAutoConnect(boolean enabled) {
            autoConnectEnabled = enabled;
            appPrefs.edit().putBoolean("auto_connect", enabled).apply();
            if (enabled && !isConnected) mainHandler.post(MainActivity.this::startScan);
        }

        @JavascriptInterface
        public void triggerAlarm() {
            mainHandler.post(() -> {
                stopAlarm();
                try {
                    Uri uri = RingtoneManager.getDefaultUri(RingtoneManager.TYPE_ALARM);
                    if (uri == null) uri = RingtoneManager.getDefaultUri(RingtoneManager.TYPE_RINGTONE);
                    alarmRingtone = RingtoneManager.getRingtone(MainActivity.this, uri);
                    if (alarmRingtone != null) {
                        if (Build.VERSION.SDK_INT >= 28) alarmRingtone.setLooping(true);
                        alarmRingtone.play();
                    }
                } catch (Exception ignored) {}
                if (vibrator != null) {
                    vibrator.vibrate(VibrationEffect.createWaveform(new long[]{0, 450, 200, 450}, 0));
                }
            });
        }

        @JavascriptInterface
        public void stopAlarm() {
            mainHandler.post(() -> {
                try { if (alarmRingtone != null && alarmRingtone.isPlaying()) alarmRingtone.stop(); } catch (Exception ignored) {}
                if (vibrator != null) vibrator.cancel();
            });
        }
    }

    @Override
    protected void onDestroy() {
        super.onDestroy();
        intentionalDisconnect = true;
        stopScan();
        if (wakeLock != null && wakeLock.isHeld()) {
            try { wakeLock.release(); } catch (Exception ignored) {}
        }
    }
}
