package com.robopet.app;

import android.Manifest;
import android.annotation.SuppressLint;
import android.app.Activity;
import android.bluetooth.BluetoothAdapter;
import android.bluetooth.BluetoothClass;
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
import android.content.BroadcastReceiver;
import android.content.ClipData;
import android.content.ContentResolver;
import android.content.ContentValues;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.hardware.Sensor;
import android.hardware.SensorEvent;
import android.hardware.SensorEventListener;
import android.hardware.SensorManager;
import android.media.Ringtone;
import android.media.RingtoneManager;
import android.net.Uri;
import android.os.BatteryManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.os.PowerManager;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.provider.MediaStore;
import android.provider.Settings;
import android.util.Base64;
import android.webkit.GeolocationPermissions;
import android.webkit.JavascriptInterface;
import android.webkit.ValueCallback;
import android.webkit.WebChromeClient;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;

import java.io.File;
import java.io.FileOutputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.UUID;
import java.util.concurrent.ConcurrentLinkedQueue;

public class MainActivity extends Activity implements SensorEventListener {

    private static final UUID SERVICE_UUID = UUID.fromString("6e400001-b5a3-f393-e0a9-e50e24dcca9e");
    private static final UUID RX_CHAR_UUID = UUID.fromString("6e400003-b5a3-f393-e0a9-e50e24dcca9e");
    private static final UUID TX_CHAR_UUID = UUID.fromString("6e400004-b5a3-f393-e0a9-e50e24dcca9e");
    private static final UUID CCCD_UUID    = UUID.fromString("00002902-0000-1000-8000-00805f9b34fb");

    private static final int FILE_CHOOSER_REQ_CODE = 2026;

    private static MainActivity instance;

    private WebView webView;
    private Handler mainHandler;
    private SharedPreferences appPrefs;
    private ValueCallback<Uri[]> filePathCallback;

    private BluetoothAdapter btAdapter;
    private BluetoothLeScanner bleScanner;
    private BluetoothGatt bluetoothGatt;
    private BluetoothGattCharacteristic rxChar;
    private BluetoothGattCharacteristic txChar;

    private boolean autoConnectEnabled = true;
    private boolean isScanning = false;
    private boolean isConnected = false;
    private boolean intentionalDisconnect = false;

    // 블루투스 기기 연결 시 키링 화면 자동 전환 설정
    private boolean btAutoSwitchEnabled = true;
    private int btAudioMode = 7;          // 7: MODE_MUSIC
    private int btCarMode = 19;           // 19: MODE_NAV
    private boolean btReturnPetOnDisc = false;

    // 스마트폰 디지털 나침반 센서
    private SensorManager sensorManager;
    private Sensor rotVectorSensor;
    private Sensor accelSensor;
    private Sensor magSensor;
    private boolean compassActive = false;
    private final float[] rotMatrix = new float[9];
    private final float[] orientVals = new float[3];
    private final float[] lastAccel = new float[3];
    private final float[] lastMag = new float[3];
    private boolean hasAccel = false;
    private boolean hasMag = false;
    private int lastPublishedHeading = -1;
    private long lastHeadingPushMs = 0L;

    private final ConcurrentLinkedQueue<byte[]> writeQueue = new ConcurrentLinkedQueue<>();
    private boolean isDraining = false;

    private PowerManager.WakeLock wakeLock;
    private Ringtone alarmRingtone;
    private Vibrator vibrator;

    private int lastSentBatPct = -1;
    private boolean lastSentCharging = false;

    // WebView JS 콜백 주입 시 역슬래시·따옴표·개행으로 인한 문법 오류 방지
    private static String jsEscape(String s) {
        if (s == null) return "";
        return s.replace("\\", "\\\\")
                .replace("'", "\\'")
                .replace("\"", "\\\"")
                .replace("\r", "")
                .replace("\n", " ");
    }

    public static void forwardNotificationToKeychain(String appName, String sender, String body) {
        MainActivity act = instance;
        if (act == null) return;
        String pkt = "N:" + appName + "|" + sender + "|" + body;
        act.enqueueBlePacket(pkt);
        String safeJs = jsEscape(appName + " · " + sender + ": " + body);
        act.evalJs("if(window.onNativeVipNotif) window.onNativeVipNotif('" + safeJs + "');");
    }

    @SuppressLint("SetJavaScriptEnabled")
    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        instance = this;
        mainHandler = new Handler(Looper.getMainLooper());
        appPrefs = getSharedPreferences("robopet_native", MODE_PRIVATE);

        autoConnectEnabled  = appPrefs.getBoolean("auto_connect", true);
        btAutoSwitchEnabled = appPrefs.getBoolean("bt_auto_on", true);
        btAudioMode         = appPrefs.getInt("bt_audio_mode", 7);
        btCarMode           = appPrefs.getInt("bt_car_mode", 19);
        btReturnPetOnDisc   = appPrefs.getBoolean("bt_disc_pet", false);

        BluetoothManager bm = (BluetoothManager) getSystemService(Context.BLUETOOTH_SERVICE);
        if (bm != null) btAdapter = bm.getAdapter();
        vibrator = (Vibrator) getSystemService(Context.VIBRATOR_SERVICE);

        sensorManager = (SensorManager) getSystemService(Context.SENSOR_SERVICE);
        if (sensorManager != null) {
            rotVectorSensor = sensorManager.getDefaultSensor(Sensor.TYPE_ROTATION_VECTOR);
            accelSensor     = sensorManager.getDefaultSensor(Sensor.TYPE_ACCELEROMETER);
            magSensor       = sensorManager.getDefaultSensor(Sensor.TYPE_MAGNETIC_FIELD);
        }

        PowerManager pm = (PowerManager) getSystemService(Context.POWER_SERVICE);
        if (pm != null) {
            wakeLock = pm.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "RoboPet::BleKeepAlive");
        }

        webView = new WebView(this);
        setContentView(webView);

        WebSettings ws = webView.getSettings();
        ws.setJavaScriptEnabled(true);
        ws.setDomStorageEnabled(true);
        ws.setDatabaseEnabled(true);
        ws.setGeolocationEnabled(true);
        ws.setAllowFileAccess(true);
        ws.setAllowContentAccess(true);
        ws.setMediaPlaybackRequiresUserGesture(false);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.LOLLIPOP) {
            ws.setMixedContentMode(WebSettings.MIXED_CONTENT_ALWAYS_ALLOW);
        }

        webView.addJavascriptInterface(new NativeBridge(), "AndroidBridge");
        webView.setWebViewClient(new WebViewClient() {
            @Override
            public void onPageFinished(WebView view, String url) {
                super.onPageFinished(view, url);
                evalJs("if(window.onNativeReady) window.onNativeReady(" + autoConnectEnabled + "," + isConnected + ");");
                evalJs("if(window.onNativeBtConfig) window.onNativeBtConfig(" + btAutoSwitchEnabled + "," + btAudioMode + "," + btCarMode + "," + btReturnPetOnDisc + ");");
                pushBatteryState(true);
            }
        });

        // WebView GPS 권한 + 갤러리 다중 파일 선택기(<input type="file" multiple>) 지원
        webView.setWebChromeClient(new WebChromeClient() {
            @Override
            public void onGeolocationPermissionsShowPrompt(String origin, GeolocationPermissions.Callback callback) {
                callback.invoke(origin, true, false);
            }

            @Override
            public boolean onShowFileChooser(WebView view, ValueCallback<Uri[]> callback, FileChooserParams fileChooserParams) {
                if (filePathCallback != null) {
                    filePathCallback.onReceiveValue(null);
                }
                filePathCallback = callback;
                try {
                    Intent intent = fileChooserParams.createIntent();
                    intent.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true);
                    startActivityForResult(intent, FILE_CHOOSER_REQ_CODE);
                    return true;
                } catch (Exception e) {
                    try {
                        Intent fallback = new Intent(Intent.ACTION_GET_CONTENT);
                        fallback.addCategory(Intent.CATEGORY_OPENABLE);
                        fallback.setType("*/*");
                        fallback.putExtra(Intent.EXTRA_MIME_TYPES, new String[]{"image/*", "video/*"});
                        fallback.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true);
                        startActivityForResult(Intent.createChooser(fallback, "짤피드 파일 선택"), FILE_CHOOSER_REQ_CODE);
                        return true;
                    } catch (Exception ex) {
                        filePathCallback = null;
                        return false;
                    }
                }
            }
        });

        registerSystemReceiver(batteryReceiver, new IntentFilter(Intent.ACTION_BATTERY_CHANGED));

        IntentFilter btFilter = new IntentFilter();
        btFilter.addAction(BluetoothDevice.ACTION_ACL_CONNECTED);
        btFilter.addAction(BluetoothDevice.ACTION_ACL_DISCONNECTED);
        registerSystemReceiver(btDeviceReceiver, btFilter);

        requestAllNeededPermissions();
        webView.loadUrl("file:///android_asset/index.html");
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        if (requestCode == FILE_CHOOSER_REQ_CODE) {
            if (filePathCallback == null) return;
            Uri[] results = null;
            if (resultCode == Activity.RESULT_OK && data != null) {
                ClipData clipData = data.getClipData();
                if (clipData != null && clipData.getItemCount() > 0) {
                    results = new Uri[clipData.getItemCount()];
                    for (int i = 0; i < clipData.getItemCount(); i++) {
                        results[i] = clipData.getItemAt(i).getUri();
                    }
                } else if (data.getData() != null) {
                    results = new Uri[]{ data.getData() };
                }
            }
            filePathCallback.onReceiveValue(results);
            filePathCallback = null;
            return;
        }
        super.onActivityResult(requestCode, resultCode, data);
    }

    private void registerSystemReceiver(BroadcastReceiver receiver, IntentFilter filter) {
        if (Build.VERSION.SDK_INT >= 33) {
            registerReceiver(receiver, filter, Context.RECEIVER_EXPORTED);
        } else {
            registerReceiver(receiver, filter);
        }
    }

    // ============================================================
    // 1. 이어폰 / 차량 블루투스 연결 감지 → 키링 화면 자동 전환
    // ============================================================
    private final BroadcastReceiver btDeviceReceiver = new BroadcastReceiver() {
        @SuppressLint("MissingPermission")
        @Override
        public void onReceive(Context context, Intent intent) {
            if (intent == null || !btAutoSwitchEnabled) return;
            if (Build.VERSION.SDK_INT >= 31 &&
                checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT) != PackageManager.PERMISSION_GRANTED) {
                return;
            }

            BluetoothDevice dev = intent.getParcelableExtra(BluetoothDevice.EXTRA_DEVICE);
            if (dev == null) return;

            String name = dev.getName();
            if (name == null) name = "";
            if (name.startsWith("RoboPet")) return;

            String action = intent.getAction();
            String kind = classifyBluetoothDevice(dev, name);
            if (kind == null) return;

            if (BluetoothDevice.ACTION_ACL_CONNECTED.equals(action)) {
                int targetMode = "car".equals(kind) ? btCarMode : btAudioMode;
                String label = ("car".equals(kind) ? "차량 연결 → " : "이어폰 연결 → ") + getModeShortName(targetMode);
                sendAutoModeToKeychain(targetMode, label, name, kind);
            } else if (BluetoothDevice.ACTION_ACL_DISCONNECTED.equals(action) && btReturnPetOnDisc) {
                sendAutoModeToKeychain(1, "블루투스 해제 → 로봇펫", name, "disc");
            }
        }
    };

    @SuppressLint("MissingPermission")
    private String classifyBluetoothDevice(BluetoothDevice dev, String rawName) {
        String low = rawName.toLowerCase(Locale.ROOT);

        BluetoothClass bc = dev.getBluetoothClass();
        if (bc != null && bc.getDeviceClass() == BluetoothClass.Device.AUDIO_VIDEO_CAR_AUDIO) {
            return "car";
        }
        String[] carKeys = {
            "car", "kia", "hyundai", "genesis", "bmw", "benz", "mercedes", "audi", "tesla",
            "avante", "sonata", "grandeur", "sorento", "santafe", "carnival", "sportage", "tucson",
            "morning", "ray", "k3", "k5", "k8", "gv70", "gv80", "ioniq", "ev6", "mycar", "차량", "자동차"
        };
        for (String k : carKeys) {
            if (low.contains(k)) return "car";
        }

        if (bc != null) {
            int major = bc.getMajorDeviceClass();
            int dc = bc.getDeviceClass();
            if (major == BluetoothClass.Device.Major.AUDIO_VIDEO &&
                (dc == BluetoothClass.Device.AUDIO_VIDEO_WEARABLE_HEADSET ||
                 dc == BluetoothClass.Device.AUDIO_VIDEO_HEADPHONES ||
                 dc == BluetoothClass.Device.AUDIO_VIDEO_HANDSFREE ||
                 dc == BluetoothClass.Device.AUDIO_VIDEO_PORTABLE_AUDIO)) {
                return "audio";
            }
        }
        String[] audioKeys = {
            "buds", "airpods", "pod", "beats", "wh-1000", "wf-1000", "sony", "bose", "jbl",
            "qcy", "marshall", "sennheiser", "headset", "headphone", "ear", "audio",
            "버즈", "에어팟", "이어폰", "헤드셋"
        };
        for (String k : audioKeys) {
            if (low.contains(k)) return "audio";
        }

        return null;
    }

    private String getModeShortName(int mode) {
        switch (mode) {
            case 0:  return "앱서랍";
            case 1:  return "로봇펫";
            case 2:  return "도트냥";
            case 3:  return "시계·타이머";
            case 4:  return "포토앨범";
            case 5:  return "커플톡톡";
            case 6:  return "메모장";
            case 7:  return "유튜브뮤직";
            case 14: return "날씨";
            case 15: return "버스알림";
            case 16: return "기기찾기";
            case 17: return "할일체크";
            case 18: return "아쿠아리움";
            case 19: return "나침반내비";
            case 20: return "미니영상";
            case 21: return "감성짤피드";
            default: return "자동화면";
        }
    }

    private void sendAutoModeToKeychain(int targetMode, String bannerLabel, String devName, String kind) {
        String cleanLabel = bannerLabel.replace(",", " ").trim();
        enqueueBlePacket("M:AUTO," + targetMode + "," + cleanLabel);
        String safeName  = jsEscape(devName == null || devName.isEmpty() ? "블루투스 기기" : devName);
        String safeLabel = jsEscape(cleanLabel);
        evalJs("if(window.onNativeBtAutoEvent) window.onNativeBtAutoEvent('" + safeName + "','" + jsEscape(kind) + "'," + targetMode + ",'" + safeLabel + "');");
    }

    // ============================================================
    // 2. 스마트폰 디지털 나침반 센서
    // ============================================================
    private void startCompassSensor() {
        if (sensorManager == null || compassActive) return;
        compassActive = true;
        lastPublishedHeading = -1;
        if (rotVectorSensor != null) {
            sensorManager.registerListener(this, rotVectorSensor, SensorManager.SENSOR_DELAY_UI);
        } else {
            if (accelSensor != null) sensorManager.registerListener(this, accelSensor, SensorManager.SENSOR_DELAY_UI);
            if (magSensor != null)   sensorManager.registerListener(this, magSensor, SensorManager.SENSOR_DELAY_UI);
        }
    }

    private void stopCompassSensor() {
        if (sensorManager == null || !compassActive) return;
        compassActive = false;
        sensorManager.unregisterListener(this);
    }

    @Override
    public void onSensorChanged(SensorEvent event) {
        if (!compassActive || event == null) return;
        float azimuthDeg = -1f;

        if (event.sensor.getType() == Sensor.TYPE_ROTATION_VECTOR) {
            SensorManager.getRotationMatrixFromVector(rotMatrix, event.values);
            SensorManager.getOrientation(rotMatrix, orientVals);
            azimuthDeg = (float) Math.toDegrees(orientVals[0]);
        } else if (event.sensor.getType() == Sensor.TYPE_ACCELEROMETER) {
            System.arraycopy(event.values, 0, lastAccel, 0, 3);
            hasAccel = true;
        } else if (event.sensor.getType() == Sensor.TYPE_MAGNETIC_FIELD) {
            System.arraycopy(event.values, 0, lastMag, 0, 3);
            hasMag = true;
        }

        if (azimuthDeg < 0f && hasAccel && hasMag) {
            if (SensorManager.getRotationMatrix(rotMatrix, null, lastAccel, lastMag)) {
                SensorManager.getOrientation(rotMatrix, orientVals);
                azimuthDeg = (float) Math.toDegrees(orientVals[0]);
            }
        }

        if (azimuthDeg >= -360f) {
            int heading = (Math.round(azimuthDeg) + 360) % 360;
            long now = System.currentTimeMillis();
            int diff = Math.abs(heading - lastPublishedHeading);
            if (diff > 180) diff = 360 - diff;

            if (lastPublishedHeading < 0 || (now - lastHeadingPushMs >= 260L && (diff >= 2 || now - lastHeadingPushMs >= 1500L))) {
                lastPublishedHeading = heading;
                lastHeadingPushMs = now;
                evalJs("if(window.onNativeHeadingUpdate) window.onNativeHeadingUpdate(" + heading + ");");
            }
        }
    }

    @Override
    public void onAccuracyChanged(Sensor sensor, int accuracy) {
    }

    // ============================================================
    // 3. 스마트폰 배터리 감지
    // ============================================================
    private final BroadcastReceiver batteryReceiver = new BroadcastReceiver() {
        @Override
        public void onReceive(Context context, Intent intent) {
            if (intent == null) return;
            int level = intent.getIntExtra(BatteryManager.EXTRA_LEVEL, -1);
            int scale = intent.getIntExtra(BatteryManager.EXTRA_SCALE, 100);
            int status = intent.getIntExtra(BatteryManager.EXTRA_STATUS, -1);
            if (level < 0 || scale <= 0) return;

            int pct = Math.round((level * 100f) / scale);
            boolean charging = (status == BatteryManager.BATTERY_STATUS_CHARGING || status == BatteryManager.BATTERY_STATUS_FULL);

            if (pct != lastSentBatPct || charging != lastSentCharging) {
                lastSentBatPct = pct;
                lastSentCharging = charging;
                if (isConnected) {
                    enqueueBlePacket("P:BAT," + pct + "," + (charging ? 1 : 0));
                }
                evalJs("if(window.onNativeBatteryUpdate) window.onNativeBatteryUpdate(" + pct + "," + charging + ");");
            }
        }
    };

    private void pushBatteryState(boolean forceBle) {
        IntentFilter ifilter = new IntentFilter(Intent.ACTION_BATTERY_CHANGED);
        Intent st = registerReceiver(null, ifilter);
        if (st == null) return;
        int level = st.getIntExtra(BatteryManager.EXTRA_LEVEL, -1);
        int scale = st.getIntExtra(BatteryManager.EXTRA_SCALE, 100);
        int status = st.getIntExtra(BatteryManager.EXTRA_STATUS, -1);
        if (level < 0 || scale <= 0) return;
        int pct = Math.round((level * 100f) / scale);
        boolean charging = (status == BatteryManager.BATTERY_STATUS_CHARGING || status == BatteryManager.BATTERY_STATUS_FULL);
        lastSentBatPct = pct;
        lastSentCharging = charging;
        if (forceBle && isConnected) {
            enqueueBlePacket("P:BAT," + pct + "," + (charging ? 1 : 0));
        }
        evalJs("if(window.onNativeBatteryUpdate) window.onNativeBatteryUpdate(" + pct + "," + charging + ");");
    }

    // ============================================================
    // 4. 권한 요청 & 키링 BLE 자동 탐색/연결
    // ============================================================
    private void requestAllNeededPermissions() {
        List<String> perms = new ArrayList<>();
        if (Build.VERSION.SDK_INT >= 31) {
            if (checkSelfPermission(Manifest.permission.BLUETOOTH_SCAN) != PackageManager.PERMISSION_GRANTED)
                perms.add(Manifest.permission.BLUETOOTH_SCAN);
            if (checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT) != PackageManager.PERMISSION_GRANTED)
                perms.add(Manifest.permission.BLUETOOTH_CONNECT);
        }
        if (Build.VERSION.SDK_INT >= 33) {
            if (checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED)
                perms.add(Manifest.permission.POST_NOTIFICATIONS);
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
                evalJs("if(window.onNativeBleConnected) window.onNativeBleConnected('" + jsEscape(devName) + "');");
                mainHandler.postDelayed(() -> pushBatteryState(true), 600);
            }
        }

        @Override
        public void onCharacteristicChanged(BluetoothGatt gatt, BluetoothGattCharacteristic characteristic) {
            if (TX_CHAR_UUID.equals(characteristic.getUuid())) {
                byte[] val = characteristic.getValue();
                if (val != null) {
                    String msg = jsEscape(new String(val, StandardCharsets.UTF_8));
                    evalJs("if(window.onNativeBleData) window.onNativeBleData('" + msg + "');");
                }
            }
        }
    };

    public void enqueueBlePacket(String cmd) {
        if (!isConnected || rxChar == null || cmd == null) return;
        writeQueue.offer(cmd.getBytes(StandardCharsets.UTF_8));
        mainHandler.post(this::drainQueue);
    }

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

    // ============================================================
    // 5. PNG 목업 캡처 갤러리 저장 & 인스타 스토리 공유 (Android 10+ MediaStore)
    // ============================================================
    private void saveAndSharePngInternal(String base64Data, String fileName, boolean openShare) {
        try {
            if (base64Data == null || base64Data.isEmpty()) return;
            String clean = base64Data;
            int comma = clean.indexOf(',');
            if (comma >= 0) clean = clean.substring(comma + 1);
            byte[] pngBytes = Base64.decode(clean, Base64.DEFAULT);

            String safeName = (fileName != null && !fileName.isEmpty())
                    ? fileName.replaceAll("[^a-zA-Z0-9._-]", "_")
                    : ("DuoRing_" + System.currentTimeMillis() + ".png");
            if (!safeName.endsWith(".png")) safeName += ".png";

            Uri savedUri = null;
            if (Build.VERSION.SDK_INT >= 29) {
                ContentResolver resolver = getContentResolver();
                ContentValues values = new ContentValues();
                values.put(MediaStore.Images.Media.DISPLAY_NAME, safeName);
                values.put(MediaStore.Images.Media.MIME_TYPE, "image/png");
                values.put(MediaStore.Images.Media.RELATIVE_PATH, Environment.DIRECTORY_PICTURES + "/DuoRing");
                values.put(MediaStore.Images.Media.IS_PENDING, 1);

                savedUri = resolver.insert(MediaStore.Images.Media.EXTERNAL_CONTENT_URI, values);
                if (savedUri != null) {
                    try (OutputStream out = resolver.openOutputStream(savedUri)) {
                        if (out != null) out.write(pngBytes);
                    }
                    values.clear();
                    values.put(MediaStore.Images.Media.IS_PENDING, 0);
                    resolver.update(savedUri, values, null, null);
                }
            } else {
                File dir = getExternalFilesDir(Environment.DIRECTORY_PICTURES);
                if (dir != null) {
                    File outFile = new File(dir, safeName);
                    try (FileOutputStream fos = new FileOutputStream(outFile)) {
                        fos.write(pngBytes);
                    }
                    savedUri = Uri.fromFile(outFile);
                }
            }

            if (savedUri != null) {
                evalJs("if(window.onNativePngSaved) window.onNativePngSaved(true,'갤러리(Pictures/DuoRing)에 저장했습니다');");
                if (openShare) {
                    final Uri shareUri = savedUri;
                    mainHandler.post(() -> {
                        try {
                            Intent share = new Intent(Intent.ACTION_SEND);
                            share.setType("image/png");
                            share.putExtra(Intent.EXTRA_STREAM, shareUri);
                            share.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
                            startActivity(Intent.createChooser(share, "인스타 스토리 · 카톡 공유"));
                        } catch (Exception ignored) {}
                    });
                }
            } else {
                evalJs("if(window.onNativePngSaved) window.onNativePngSaved(false,'이미지 저장에 실패했습니다');");
            }
        } catch (Exception e) {
            evalJs("if(window.onNativePngSaved) window.onNativePngSaved(false,'이미지 변환 중 오류가 발생했습니다');");
        }
    }

    // ============================================================
    // 6. WebView <-> Android 네이티브 브릿지
    // ============================================================
    public class NativeBridge {
        @JavascriptInterface
        public void sendBle(String cmd) {
            enqueueBlePacket(cmd);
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
        public void setBtAutoConfig(boolean enabled, int audioMode, int carMode, boolean returnPet) {
            btAutoSwitchEnabled = enabled;
            btAudioMode = audioMode;
            btCarMode = carMode;
            btReturnPetOnDisc = returnPet;
            appPrefs.edit()
                    .putBoolean("bt_auto_on", enabled)
                    .putInt("bt_audio_mode", audioMode)
                    .putInt("bt_car_mode", carMode)
                    .putBoolean("bt_disc_pet", returnPet)
                    .apply();
        }

        @JavascriptInterface
        public void testBtAutoSwitch(String kind) {
            boolean isCar = "car".equals(kind);
            int targetMode = isCar ? btCarMode : btAudioMode;
            String label = (isCar ? "차량 연결 → " : "이어폰 연결 → ") + getModeShortName(targetMode);
            sendAutoModeToKeychain(targetMode, label, isCar ? "차량 테스트" : "이어폰 테스트", isCar ? "car" : "audio");
        }

        @JavascriptInterface
        public void setCompassActive(boolean active) {
            mainHandler.post(() -> {
                if (active) startCompassSensor();
                else stopCompassSensor();
            });
        }

        @JavascriptInterface
        public void openNotifAccessSettings() {
            mainHandler.post(() -> {
                try {
                    startActivity(new Intent(Settings.ACTION_NOTIFICATION_LISTENER_SETTINGS));
                } catch (Exception ignored) {}
            });
        }

        @JavascriptInterface
        public boolean isNotifAccessEnabled() {
            String flat = Settings.Secure.getString(getContentResolver(), "enabled_notification_listeners");
            return flat != null && flat.contains(getPackageName());
        }

        @JavascriptInterface
        public void saveVipSettings(boolean enabled, String appsCsv, String keywordsCsv) {
            appPrefs.edit()
                    .putBoolean("vip_enabled", enabled)
                    .putString("vip_apps", appsCsv != null ? appsCsv : "kakao,insta,call,msg")
                    .putString("vip_keywords", keywordsCsv != null ? keywordsCsv : "")
                    .apply();
        }

        @JavascriptInterface
        public void sendTestNotif(String app, String sender, String msg) {
            forwardNotificationToKeychain(
                    app != null && !app.isEmpty() ? app : "카톡",
                    sender != null && !sender.isEmpty() ? sender : "내 사랑",
                    msg != null && !msg.isEmpty() ? msg : "오늘 저녁 뭐 먹을까?"
            );
        }

        @JavascriptInterface
        public void saveAndSharePng(String base64Data, String fileName, boolean openShare) {
            new Thread(() -> saveAndSharePngInternal(base64Data, fileName, openShare)).start();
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
        instance = null;
        intentionalDisconnect = true;
        stopScan();
        stopCompassSensor();
        try { unregisterReceiver(batteryReceiver); } catch (Exception ignored) {}
        try { unregisterReceiver(btDeviceReceiver); } catch (Exception ignored) {}
        if (wakeLock != null && wakeLock.isHeld()) {
            try { wakeLock.release(); } catch (Exception ignored) {}
        }
    }
                                            }
