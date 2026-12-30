package com.virtualwiiu.gamepad

import android.annotation.SuppressLint
import android.app.PendingIntent
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.graphics.ImageFormat
import android.hardware.Sensor
import android.hardware.SensorEvent
import android.hardware.SensorEventListener
import android.hardware.SensorManager
import android.hardware.camera2.CameraCaptureSession
import android.hardware.camera2.CameraCharacteristics
import android.hardware.camera2.CameraDevice
import android.hardware.camera2.CameraManager
import android.hardware.camera2.CaptureRequest
import android.util.Range
import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbDeviceConnection
import android.hardware.usb.UsbManager
import android.media.AudioDeviceInfo
import android.media.AudioManager
import android.media.ImageReader
import android.os.BatteryManager
import android.os.Build
import android.os.Handler
import android.os.HandlerThread
import android.os.VibrationEffect
import android.os.Vibrator
import android.os.VibratorManager
import android.util.Log
import android.view.Surface
import androidx.core.content.ContextCompat
import java.io.File
import java.io.FileOutputStream

object SupportedWifiIds {
    private val pairs = setOf(
        0x0846 to 0x9055, // Netgear A6150
        0x0BDA to 0xB812, 0x0BDA to 0xB82C, 0x0BDA to 0xB81A,
        0x2357 to 0x012D, 0x2357 to 0x0138, 0x2357 to 0x0115,
        0x0B05 to 0x1841, 0x0B05 to 0x184C, 0x0B05 to 0x19AA,
        0x13B1 to 0x0043,
        0x2001 to 0x331C, 0x2001 to 0x331E,
        0x7392 to 0xB822, 0x7392 to 0xC822,
        0x20F4 to 0x808A,
    )

    fun isSupported(device: UsbDevice): Boolean = (device.vendorId to device.productId) in pairs
}

class UsbWifiController(
    private val context: Context,
    private val bridge: NativeBridge,
    private val firmwareDir: String,
    private val onStateChanged: () -> Unit,
) {
    companion object {
        private const val TAG = "VWUG-USB"
        const val ACTION_USB_PERMISSION = "com.virtualwiiu.gamepad.USB_PERMISSION"
    }

    private val usbManager = context.getSystemService(Context.USB_SERVICE) as UsbManager
    private var connection: UsbDeviceConnection? = null
    private var activeDeviceId: Int = -1
    private var registered = false

    private val receiver = object : BroadcastReceiver() {
        override fun onReceive(ctx: Context, intent: Intent) {
            when (intent.action) {
                ACTION_USB_PERMISSION -> {
                    val dev = intent.getUsbDeviceExtra()
                    val granted = intent.getBooleanExtra(UsbManager.EXTRA_PERMISSION_GRANTED, false)
                    if (granted && dev != null && SupportedWifiIds.isSupported(dev)) {
                        openDevice(dev)
                    }
                    onStateChanged()
                }
                UsbManager.ACTION_USB_DEVICE_ATTACHED -> {
                    val dev = intent.getUsbDeviceExtra()
                    if (dev != null && SupportedWifiIds.isSupported(dev)) {
                        probeOrRequest(dev)
                    }
                }
                UsbManager.ACTION_USB_DEVICE_DETACHED -> {
                    val dev = intent.getUsbDeviceExtra()
                    if (dev != null && dev.deviceId == activeDeviceId) {
                        detach()
                    }
                }
            }
        }
    }

    private fun Intent.getUsbDeviceExtra(): UsbDevice? =
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            getParcelableExtra(UsbManager.EXTRA_DEVICE, UsbDevice::class.java)
        } else {
            @Suppress("DEPRECATION")
            getParcelableExtra(UsbManager.EXTRA_DEVICE)
        }

    fun start() {
        if (!registered) {
            val filter = IntentFilter().apply {
                addAction(ACTION_USB_PERMISSION)
                addAction(UsbManager.ACTION_USB_DEVICE_ATTACHED)
                addAction(UsbManager.ACTION_USB_DEVICE_DETACHED)
            }
            ContextCompat.registerReceiver(context, receiver, filter, ContextCompat.RECEIVER_NOT_EXPORTED)
            registered = true
        }
        scanConnected()
    }

    fun stop() {
        if (registered) {
            try { context.unregisterReceiver(receiver) } catch (_: Throwable) {}
            registered = false
        }
        detach()
    }

    fun scanConnected() {
        val dev = usbManager.deviceList.values.firstOrNull { SupportedWifiIds.isSupported(it) } ?: return
        if (dev.deviceId == activeDeviceId && connection != null) return
        probeOrRequest(dev)
    }

    private fun probeOrRequest(device: UsbDevice) {
        if (usbManager.hasPermission(device)) {
            openDevice(device)
        } else {
            val flags = PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_MUTABLE
            val pi = PendingIntent.getBroadcast(context, 0, Intent(ACTION_USB_PERMISSION).setPackage(context.packageName), flags)
            usbManager.requestPermission(device, pi)
        }
    }

    private fun openDevice(device: UsbDevice) {
        detach()
        val conn = usbManager.openDevice(device)
        if (conn == null) {
            Log.e(TAG, "UsbManager.openDevice returned null for ${device.productName}")
            return
        }
        val fd = conn.fileDescriptor
        val name = device.productName ?: "RTL8822BU"
        connection = conn
        activeDeviceId = device.deviceId
        Thread({
            val err = bridge.nativeAttachUsbWifi(fd, device.vendorId, device.productId, name, firmwareDir)
            if (err != null) {
                Log.e(TAG, "nativeAttachUsbWifi failed: $err")
            } else {
                Log.i(TAG, "Attached $name (fd=$fd)")
            }
            onStateChanged()
        }, "VWUG-USB-Open").start()
    }

    fun detach() {
        if (connection != null) {
            bridge.nativeDetachUsbWifi()
            try { connection?.close() } catch (_: Throwable) {}
            connection = null
            activeDeviceId = -1
            onStateChanged()
        }
    }
}

class HostSensorsController(
    private val context: Context,
    private val bridge: NativeBridge,
) : SensorEventListener {

    private val sensorManager = context.getSystemService(Context.SENSOR_SERVICE) as SensorManager
    private val audioManager = context.getSystemService(Context.AUDIO_SERVICE) as AudioManager
    private val vibrator: Vibrator? = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
        (context.getSystemService(Context.VIBRATOR_MANAGER_SERVICE) as? VibratorManager)?.defaultVibrator
    } else {
        @Suppress("DEPRECATION")
        context.getSystemService(Context.VIBRATOR_SERVICE) as? Vibrator
    }

    private val accSensor = sensorManager.getDefaultSensor(Sensor.TYPE_ACCELEROMETER)
    private val gyroSensor = sensorManager.getDefaultSensor(Sensor.TYPE_GYROSCOPE)

    @Volatile var motionEnabled = true
        set(value) {
            field = value
            if (!value) bridge.nativeSetMotion(0f, 1f, 0f, 0f, 0f, 0f)
        }

    private val accG = floatArrayOf(0f, 1f, 0f)
    private val gyroRad = floatArrayOf(0f, 0f, 0f)
    private var displayRotation = Surface.ROTATION_90
    private var lastRumbling = false

    fun setDisplayRotation(rotation: Int) {
        displayRotation = rotation
    }

    fun start() {
        // 5000 us = 200 Hz (matches real GamePad's 180 Hz UIC IMU rate, within Android's
        // non-privileged 200 Hz cap so no HIGH_SAMPLING_RATE_SENSORS permission is needed).
        accSensor?.let { sensorManager.registerListener(this, it, 5000) }
        gyroSensor?.let { sensorManager.registerListener(this, it, 5000) }
    }

    fun stop() {
        sensorManager.unregisterListener(this)
        setRumble(false)
    }

    fun syncHostPowerAndAudio() {
        val intent = context.registerReceiver(null, IntentFilter(Intent.ACTION_BATTERY_CHANGED))
        val level = intent?.getIntExtra(BatteryManager.EXTRA_LEVEL, -1) ?: -1
        val scale = intent?.getIntExtra(BatteryManager.EXTRA_SCALE, 100) ?: 100
        val plugged = intent?.getIntExtra(BatteryManager.EXTRA_PLUGGED, 0) ?: 0
        val battStatus = intent?.getIntExtra(BatteryManager.EXTRA_STATUS, -1) ?: -1
        val pct = if (level >= 0 && scale > 0) (level * 100) / scale else 100
        val gpLevel = when {
            pct >= 75 -> 6
            pct >= 50 -> 5
            pct >= 25 -> 4
            pct >= 15 -> 3 // Low battery -> solid Red LED
            else -> 2      // Critically low -> blinking Red LED
        }
        val charger = plugged != 0
        val charging = charger && battStatus == BatteryManager.BATTERY_STATUS_CHARGING && pct < 100

        val outputs = audioManager.getDevices(AudioManager.GET_DEVICES_OUTPUTS)
        val headphones = outputs.any { d ->
            when (d.type) {
                AudioDeviceInfo.TYPE_WIRED_HEADSET,
                AudioDeviceInfo.TYPE_WIRED_HEADPHONES,
                AudioDeviceInfo.TYPE_USB_HEADSET,
                AudioDeviceInfo.TYPE_BLUETOOTH_A2DP,
                AudioDeviceInfo.TYPE_BLE_HEADSET -> true
                else -> false
            }
        }
        bridge.nativeSetHostState(gpLevel, charger, charging, headphones)
    }

    fun setRumble(rumbling: Boolean) {
        if (rumbling == lastRumbling) return
        lastRumbling = rumbling
        val vib = vibrator ?: return
        if (!vib.hasVibrator()) return
        try {
            if (rumbling) {
                vib.vibrate(VibrationEffect.createWaveform(longArrayOf(0, 80), intArrayOf(0, 180), 0))
            } else {
                vib.cancel()
            }
        } catch (_: Throwable) {}
    }

    override fun onSensorChanged(event: SensorEvent) {
        if (!motionEnabled) return
        val x = event.values[0]
        val y = event.values[1]
        val z = event.values[2]
        // Remap Android device sensor frame -> GamePad landscape frame:
        // GamePad: [0]=+right, [1]=+out of screen, [2]=+toward player (det = +1 proper rotation)
        val (gx, gy, gz) = when (displayRotation) {
            Surface.ROTATION_0 -> Triple(x, z, -y)     // natural-landscape tablet
            Surface.ROTATION_180 -> Triple(-x, z, y)   // natural-landscape tablet inverted
            Surface.ROTATION_270 -> Triple(y, z, x)    // phone reverse landscape (USB-C left)
            else -> Triple(-y, z, -x)                  // phone standard landscape (ROTATION_90, USB-C right)
        }
        when (event.sensor.type) {
            Sensor.TYPE_ACCELEROMETER -> {
                accG[0] = gx / SensorManager.GRAVITY_EARTH
                accG[1] = gy / SensorManager.GRAVITY_EARTH
                accG[2] = gz / SensorManager.GRAVITY_EARTH
                bridge.nativeSetMotion(accG[0], accG[1], accG[2], gyroRad[0], gyroRad[1], gyroRad[2])
            }
            Sensor.TYPE_GYROSCOPE -> {
                gyroRad[0] = gx
                gyroRad[1] = gy
                gyroRad[2] = gz
                bridge.nativeSetMotion(accG[0], accG[1], accG[2], gyroRad[0], gyroRad[1], gyroRad[2])
            }
        }
    }

    override fun onAccuracyChanged(sensor: Sensor?, accuracy: Int) {}
}

class FrontCameraController(
    private val context: Context,
    private val bridge: NativeBridge,
) {
    companion object {
        private const val TAG = "VWUG-Cam"
    }

    private val cameraManager = context.getSystemService(Context.CAMERA_SERVICE) as CameraManager
    private var thread: HandlerThread? = null
    private var handler: Handler? = null
    private var cameraDevice: CameraDevice? = null
    private var captureSession: CameraCaptureSession? = null
    private var imageReader: ImageReader? = null
    private var running = false
    private var sensorOrientation = 270
    private var displayRotation = Surface.ROTATION_90
    private var targetFpsRange: Range<Int>? = null

    @Volatile var permitted = false

    fun setDisplayRotation(rotation: Int) {
        displayRotation = rotation
    }

    fun sync(wantCamera: Boolean) {
        val shouldRun = wantCamera && permitted
        if (shouldRun && !running) start()
        else if (!shouldRun && running) stop()
    }

    @SuppressLint("MissingPermission")
    private fun start() {
        val camId = cameraManager.cameraIdList.firstOrNull { id ->
            cameraManager.getCameraCharacteristics(id).get(CameraCharacteristics.LENS_FACING) ==
                CameraCharacteristics.LENS_FACING_FRONT
        } ?: return
        val chars = cameraManager.getCameraCharacteristics(camId)
        sensorOrientation = chars.get(CameraCharacteristics.SENSOR_ORIENTATION) ?: 270
        val map = chars.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP)
        val sizes = map?.getOutputSizes(ImageFormat.YUV_420_888) ?: emptyArray()
        val chosen = sizes.firstOrNull { it.width == 640 && it.height == 480 }
            ?: sizes.filter { it.width >= 640 && it.height >= 480 }
                .minByOrNull { it.width * it.height }
            ?: sizes.firstOrNull()
        val capW = chosen?.width ?: 640
        val capH = chosen?.height ?: 480
        // Pick a locked 30 fps AE range if advertised so indoor lighting doesn't drop camera to 15 fps
        val fpsRanges = chars.get(CameraCharacteristics.CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES)
        targetFpsRange = fpsRanges?.firstOrNull { it.lower == 30 && it.upper == 30 }
            ?: fpsRanges?.filter { it.upper >= 30 }?.maxByOrNull { it.lower }
        Log.i(TAG, "Opening front camera id=$camId size=${capW}x${capH} fps=$targetFpsRange sensorOri=$sensorOrientation rot=$displayRotation")

        running = true
        val ht = HandlerThread("VWUG-Cam").apply { start() }
        thread = ht
        val h = Handler(ht.looper)
        handler = h

        val reader = ImageReader.newInstance(capW, capH, ImageFormat.YUV_420_888, 2)
        reader.setOnImageAvailableListener({ r ->
            val img = r.acquireLatestImage() ?: return@setOnImageAvailableListener
            try {
                val dispDeg = when (displayRotation) {
                    Surface.ROTATION_90 -> 90
                    Surface.ROTATION_180 -> 180
                    Surface.ROTATION_270 -> 270
                    else -> 0
                }
                val flip180 = ((sensorOrientation + dispDeg) % 360) == 180
                val yp = img.planes[0]
                val up = img.planes[1]
                val vp = img.planes[2]
                bridge.nativeSubmitCameraYuv420(
                    yp.buffer, up.buffer, vp.buffer,
                    img.width, img.height,
                    yp.rowStride, up.rowStride, vp.rowStride,
                    up.pixelStride, vp.pixelStride,
                    flip180,
                )
            } finally {
                img.close()
            }
        }, h)
        imageReader = reader

        try {
            cameraManager.openCamera(camId, object : CameraDevice.StateCallback() {
                override fun onOpened(camera: CameraDevice) {
                    cameraDevice = camera
                    val surface = reader.surface
                    @Suppress("DEPRECATION")
                    camera.createCaptureSession(listOf(surface), object : CameraCaptureSession.StateCallback() {
                        override fun onConfigured(session: CameraCaptureSession) {
                            captureSession = session
                            val req = camera.createCaptureRequest(CameraDevice.TEMPLATE_PREVIEW).apply {
                                addTarget(surface)
                                targetFpsRange?.let { set(CaptureRequest.CONTROL_AE_TARGET_FPS_RANGE, it) }
                            }
                            session.setRepeatingRequest(req.build(), null, h)
                            Log.i(TAG, "Front camera streaming")
                        }
                        override fun onConfigureFailed(session: CameraCaptureSession) {
                            Log.e(TAG, "Camera capture session configure failed")
                            stop()
                        }
                    }, h)
                }
                override fun onDisconnected(camera: CameraDevice) { stop() }
                override fun onError(camera: CameraDevice, error: Int) {
                    Log.e(TAG, "Camera error $error")
                    stop()
                }
            }, h)
        } catch (t: Throwable) {
            Log.e(TAG, "openCamera failed: ${t.message}")
            stop()
        }
    }

    fun stop() {
        running = false
        try { captureSession?.close() } catch (_: Throwable) {}
        try { cameraDevice?.close() } catch (_: Throwable) {}
        try { imageReader?.close() } catch (_: Throwable) {}
        captureSession = null
        cameraDevice = null
        imageReader = null
        thread?.quitSafely()
        thread = null
        handler = null
    }
}

fun extractWifiFirmware(context: Context): String {
    val dir = File(context.filesDir, "firmware").apply { mkdirs() }
    val target = File(dir, "rtw8822b_fw.bin")
    if (!target.exists() || target.length() == 0L) {
        context.assets.open("firmware/rtw8822b_fw.bin").use { input ->
            FileOutputStream(target).use { output -> input.copyTo(output) }
        }
    }
    return dir.absolutePath
}
