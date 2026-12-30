package com.virtualwiiu.gamepad

import android.app.Activity
import android.content.Context
import android.hardware.ConsumerIrManager
import android.nfc.NfcAdapter
import android.nfc.Tag
import android.nfc.tech.NfcA
import android.nfc.tech.NfcF
import android.os.Bundle
import android.util.Log
import android.view.Surface
import org.json.JSONObject
import java.io.ByteArrayOutputStream
import java.net.HttpURLConnection
import java.net.URL
import java.util.concurrent.Executors
import kotlin.math.abs

data class GamePadStatus(
    val power: Int = 0, // 0=Off, 1=Standby, 2=Running
    val bootMode: Int = 0,
    val wakeListening: Boolean = false,
    val wakeChannel: Int = 0,
    val wifiActive: Boolean = false,
    val wifiLinked: Boolean = false,
    val wifiChannel: Int = 0,
    val wifiRssi: Int = 0,
    val wifiAdapter: String = "",
    val wifiSsid: String = "",
    val wifiError: String = "",
    val rumbling: Boolean = false,
    val cameraOn: Boolean = false,
    val micOn: Boolean = false,
    val nfcDiscovering: Boolean = false,
    val homeLed: Float = 0f,     // 0..1 live HOME LED brightness from UIC 0x0C/0x08/0x14
    val batteryLed: Int = 0,     // 0=Off, 1=Blue, 2=BlueBlink, 3=Red, 4=RedBlink, 5=Amber
)

class NativeBridge(private val context: Context) {

    companion object {
        private const val TAG = "VWUG-JNI"
        init {
            System.loadLibrary("vwug_android")
        }
    }

    private val irManager: ConsumerIrManager? =
        context.getSystemService(Context.CONSUMER_IR_SERVICE) as? ConsumerIrManager
    private val irExecutor = Executors.newSingleThreadExecutor()
    private val nfcAdapter: NfcAdapter? = NfcAdapter.getDefaultAdapter(context)

    @Volatile private var activityRef: Activity? = null
    @Volatile private var activityResumed = false
    @Volatile private var nfcDiscovering = false
    @Volatile private var nfcLock = Any()
    @Volatile private var activeNfcA: NfcA? = null
    @Volatile private var activeNfcF: NfcF? = null
    @Volatile private var irRangesLogged = false

    @Volatile var onProvisionProgressCb: ((Float, String, String) -> Unit)? = null

    val hasIrBlaster: Boolean
        get() = try { irManager?.hasIrEmitter() == true } catch (_: Throwable) { false }

    init {
        try {
            val has = irManager?.hasIrEmitter() == true
            val ranges = if (has) irManager?.carrierFrequencies?.joinToString { "${it.minFrequency}..${it.maxFrequency}" } else "none"
            Log.i("VWUG-IR", "Init ConsumerIrManager hasIr=$has ranges=[$ranges]")
        } catch (t: Throwable) {
            Log.w("VWUG-IR", "Init ConsumerIrManager failed: ${t.message}")
        }
    }

    val hasNfc: Boolean
        get() = nfcAdapter != null

    val nfcEnabled: Boolean
        get() = nfcAdapter?.isEnabled == true

    fun bindActivity(activity: Activity?) {
        activityRef = activity
        if (activity == null) activityResumed = false
    }

    fun onActivityResume() {
        activityResumed = true
        enableForegroundNfcReader()
    }

    fun onActivityPause() {
        activityResumed = false
        val act = activityRef ?: return
        try {
            nfcAdapter?.disableReaderMode(act)
        } catch (_: Throwable) {}
        closeActiveTag()
    }

    // ---- Native entrypoints
    external fun nativeInit()
    external fun nativeHasFirmware(dataDir: String): Boolean
    external fun nativeDownloadFirmware(dataDir: String, regionIdx: Int, commonKeyHex: String): String?
    external fun nativeCancelDownload()
    external fun nativeAttachUsbWifi(fd: Int, vid: Int, pid: Int, productName: String, firmwareDir: String): String?
    external fun nativeDetachUsbWifi()
    external fun nativeStart(dataDir: String, startOff: Boolean): String?
    external fun nativeStop()
    external fun nativeSetSurface(surface: Surface?)
    external fun nativeTickDisplay()
    external fun nativeSetInput(
        buttons: Int, l3: Boolean, r3: Boolean, power: Boolean,
        lx: Float, ly: Float, rx: Float, ry: Float,
        touch: Boolean, tx: Int, ty: Int
    )
    external fun nativePressPower()
    external fun nativePressSync()
    external fun nativePressTv()
    external fun nativeSetVolume(slider0to255: Int)
    external fun nativeSetMotion(ax: Float, ay: Float, az: Float, gx: Float, gy: Float, gz: Float)
    external fun nativeSetHostState(battery1to6: Int, chargerIn: Boolean, charging: Boolean, headphonesIn: Boolean)
    external fun nativeGetLedState(): Int
    external fun nativeSetMicPermitted(permitted: Boolean)
    external fun nativeSubmitCameraFrame(rgbx640x480: ByteArray)
    external fun nativeSubmitCameraYuv420(
        yBuf: java.nio.ByteBuffer, uBuf: java.nio.ByteBuffer, vBuf: java.nio.ByteBuffer,
        srcW: Int, srcH: Int,
        yRow: Int, uRow: Int, vRow: Int,
        uPix: Int, vPix: Int, flip180: Boolean
    )
    external fun nativeOnNfcTagA(uid: ByteArray, atqa: ByteArray, sak: Byte)
    external fun nativeOnNfcTagF(idm: ByteArray, pmm: ByteArray, systemCode: Int)
    external fun nativeOnNfcTagRemoved()
    external fun nativeGetStatusJson(): String

    fun pollStatus(): GamePadStatus {
        return try {
            val j = JSONObject(nativeGetStatusJson())
            GamePadStatus(
                power = j.optInt("power", 0),
                bootMode = j.optInt("bootMode", 0),
                wakeListening = j.optBoolean("wakeListening", false),
                wakeChannel = j.optInt("wakeChannel", 0),
                wifiActive = j.optBoolean("wifiActive", false),
                wifiLinked = j.optBoolean("wifiLinked", false),
                wifiChannel = j.optInt("wifiChannel", 0),
                wifiRssi = j.optInt("wifiRssi", 0),
                wifiAdapter = j.optString("wifiAdapter", ""),
                wifiSsid = j.optString("wifiSsid", ""),
                wifiError = j.optString("wifiError", ""),
                rumbling = j.optBoolean("rumbling", false),
                cameraOn = j.optBoolean("cameraOn", false),
                micOn = j.optBoolean("micOn", false),
                nfcDiscovering = j.optBoolean("nfcDiscovering", false),
                homeLed = j.optDouble("homeLed", 0.0).toFloat(),
                batteryLed = j.optInt("batteryLed", 0),
            )
        } catch (_: Throwable) {
            GamePadStatus()
        }
    }

    // ---- Callbacks invoked from native C++ (vwug_jni.cpp)

    @Suppress("unused")
    fun httpGetFromNative(urlStr: String): ByteArray? {
        var conn: HttpURLConnection? = null
        return try {
            conn = (URL(urlStr).openConnection() as HttpURLConnection).apply {
                connectTimeout = 30_000
                readTimeout = 180_000
                instanceFollowRedirects = true
                requestMethod = "GET"
            }
            if (conn.responseCode != HttpURLConnection.HTTP_OK) return null
            conn.inputStream.use { input ->
                val out = ByteArrayOutputStream()
                val buf = ByteArray(16384)
                while (true) {
                    val n = input.read(buf)
                    if (n <= 0) break
                    out.write(buf, 0, n)
                }
                out.toByteArray()
            }
        } catch (t: Throwable) {
            Log.e(TAG, "HTTP GET failed for $urlStr: ${t.message}")
            null
        } finally {
            conn?.disconnect()
        }
    }

    @Suppress("unused")
    fun irTransmitFromNative(carrierHz: Int, pattern: IntArray) {
        val mgr = irManager ?: return
        if (pattern.isEmpty()) return
        val copy = pattern.copyOf()
        irExecutor.execute {
            try {
                if (!mgr.hasIrEmitter()) {
                    Log.w("VWUG-IR", "hasIrEmitter() == false")
                    return@execute
                }
                val ranges = mgr.carrierFrequencies
                if (!irRangesLogged) {
                    irRangesLogged = true
                    val desc = ranges?.joinToString { "${it.minFrequency}..${it.maxFrequency}" } ?: "null"
                    Log.i("VWUG-IR", "Supported carrier frequencies: [$desc]")
                }
                val freq = clampCarrierFrequency(carrierHz, ranges)
                Log.i("VWUG-IR", "ConsumerIrManager.transmit(freq=$freq, len=${copy.size})")
                mgr.transmit(freq, copy)
            } catch (t: Throwable) {
                Log.e("VWUG-IR", "IR transmit failed: ${t.javaClass.simpleName}: ${t.message}")
            }
        }
    }

    private fun clampCarrierFrequency(
        requested: Int,
        ranges: Array<ConsumerIrManager.CarrierFrequencyRange>?
    ): Int {
        if (ranges.isNullOrEmpty()) return requested
        for (r in ranges) {
            if (requested in r.minFrequency..r.maxFrequency) return requested
        }
        var best = requested
        var bestDist = Int.MAX_VALUE
        for (r in ranges) {
            val clamped = requested.coerceIn(r.minFrequency, r.maxFrequency)
            val dist = abs(clamped - requested)
            if (dist < bestDist) {
                bestDist = dist
                best = clamped
            }
        }
        return best
    }

    @Suppress("unused")
    fun nfcSetDiscoveryFromNative(active: Boolean) {
        nfcDiscovering = active
        Log.i("VWUG-NFC", "Discovery=$active")
        if (!active) {
            closeActiveTag()
            nativeOnNfcTagRemoved()
        }
        activityRef?.runOnUiThread {
            if (activityResumed) enableForegroundNfcReader()
        }
    }

    @Suppress("unused")
    fun nfcTransceiveFromNative(tx: ByteArray): ByteArray? {
        synchronized(nfcLock) {
            return try {
                activeNfcA?.let { tag ->
                    if (!tag.isConnected) tag.connect()
                    val resp = tag.transceive(tx)
                    // Android NfcA returns empty array on Type 2 WRITE (0xA2) ACK; BCM20791 NCI expects 0x0A.
                    if (resp.isEmpty() && tx.isNotEmpty() && (tx[0].toInt() and 0xFF) == 0xA2) {
                        byteArrayOf(0x0A)
                    } else {
                        resp
                    }
                } ?: activeNfcF?.let { tag ->
                    if (!tag.isConnected) tag.connect()
                    tag.transceive(tx)
                }
            } catch (t: Throwable) {
                Log.d("VWUG-NFC", "NFC transceive ended (tag removed): ${t.message}")
                closeActiveTagLocked()
                nativeOnNfcTagRemoved()
                null
            }
        }
    }

    @Suppress("unused")
    fun onProvisionProgress(fraction: Float, stage: String, detail: String) {
        onProvisionProgressCb?.invoke(fraction, stage, detail)
    }

    // Always keep Reader Mode active while foregrounded so Android's system NFC dispatcher
    // never plays a sound or pops up "No supported application for this NFC tag".
    private fun enableForegroundNfcReader() {
        val act = activityRef ?: return
        val adapter = nfcAdapter ?: return
        if (!adapter.isEnabled) return
        try {
            val flags = NfcAdapter.FLAG_READER_NFC_A or
                NfcAdapter.FLAG_READER_NFC_F or
                NfcAdapter.FLAG_READER_SKIP_NDEF_CHECK or
                NfcAdapter.FLAG_READER_NO_PLATFORM_SOUNDS
            val extras = Bundle().apply {
                putInt(NfcAdapter.EXTRA_READER_PRESENCE_CHECK_DELAY, 250)
            }
            adapter.enableReaderMode(act, { tag -> handleNfcTag(tag) }, flags, extras)
        } catch (t: Throwable) {
            Log.w("VWUG-NFC", "enableReaderMode failed: ${t.message}")
        }
    }

    private fun handleNfcTag(tag: Tag) {
        synchronized(nfcLock) {
            closeActiveTagLocked()
            val nfcA = NfcA.get(tag)
            if (nfcA != null) {
                try {
                    nfcA.connect()
                    nfcA.timeout = 300
                    activeNfcA = nfcA
                    val uid = tag.id ?: ByteArray(0)
                    val atqa = nfcA.atqa ?: byteArrayOf(0x44, 0x00)
                    val sak = (nfcA.sak.toInt() and 0xFF).toByte()
                    nativeOnNfcTagA(uid, atqa, sak)
                    Log.i(TAG, "NFC-A tag detected (${uid.size}B UID)")
                    return
                } catch (t: Throwable) {
                    Log.w(TAG, "NfcA connect failed: ${t.message}")
                    try { nfcA.close() } catch (_: Throwable) {}
                }
            }
            val nfcF = NfcF.get(tag)
            if (nfcF != null) {
                try {
                    nfcF.connect()
                    nfcF.timeout = 300
                    activeNfcF = nfcF
                    val idm = tag.id ?: ByteArray(8)
                    val pmm = nfcF.manufacturer ?: ByteArray(8)
                    val scBytes = nfcF.systemCode
                    val sysCode = if (scBytes != null && scBytes.size >= 2) {
                        ((scBytes[0].toInt() and 0xFF) shl 8) or (scBytes[1].toInt() and 0xFF)
                    } else 0
                    nativeOnNfcTagF(idm, pmm, sysCode)
                    Log.i(TAG, "NFC-F FeliCa tag detected (sys=0x${sysCode.toString(16)})")
                } catch (t: Throwable) {
                    Log.w(TAG, "NfcF connect failed: ${t.message}")
                    try { nfcF.close() } catch (_: Throwable) {}
                }
            }
        }
    }

    private fun closeActiveTag() {
        synchronized(nfcLock) { closeActiveTagLocked() }
    }

    private fun closeActiveTagLocked() {
        try { activeNfcA?.close() } catch (_: Throwable) {}
        try { activeNfcF?.close() } catch (_: Throwable) {}
        activeNfcA = null
        activeNfcF = null
    }
}
