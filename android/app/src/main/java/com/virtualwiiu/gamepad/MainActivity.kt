package com.virtualwiiu.gamepad

import android.Manifest
import android.annotation.SuppressLint
import android.content.Intent
import android.content.pm.PackageManager
import android.os.Build
import android.os.Bundle
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.Surface
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.view.WindowManager
import androidx.activity.ComponentActivity
import androidx.activity.OnBackPressedCallback
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.waitForUpOrCancellation
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.PowerSettingsNew
import androidx.compose.material.icons.rounded.Sync
import androidx.compose.material.icons.rounded.Tune
import androidx.compose.material.icons.rounded.Tv
import androidx.compose.material3.Button
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.IconButtonDefaults
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.ListItem
import androidx.compose.material3.ListItemDefaults
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.ModalBottomSheet
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.SegmentedButton
import androidx.compose.material3.SegmentedButtonDefaults
import androidx.compose.material3.SingleChoiceSegmentedButtonRow
import androidx.compose.material3.Slider
import androidx.compose.material3.Surface
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.darkColorScheme
import androidx.compose.material3.dynamicDarkColorScheme
import androidx.compose.material3.rememberModalBottomSheetState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.unit.dp
import androidx.compose.ui.viewinterop.AndroidView
import androidx.core.content.ContextCompat
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.WindowInsetsControllerCompat
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.withContext

class MainActivity : ComponentActivity() {

    private lateinit var bridge: NativeBridge
    private lateinit var usbWifi: UsbWifiController
    private lateinit var hostSensors: HostSensorsController
    private lateinit var frontCamera: FrontCameraController
    private lateinit var inputState: GamePadInputState
    private lateinit var dataDir: String

    private val statusState = mutableStateOf(GamePadStatus())
    private val hasFirmwareState = mutableStateOf(false)
    private val showSheetState = mutableStateOf(false)
    private val showSetupState = mutableStateOf(false)
    private val motionEnabledState = mutableStateOf(true)
    private val touchControlsState = mutableStateOf(false)
    private val volumeState = mutableFloatStateOf(1f)

    private var permissionRequestPending = false

    private val permissionLauncher = registerForActivityResult(
        ActivityResultContracts.RequestMultiplePermissions()
    ) { results ->
        permissionRequestPending = false
        bridge.nativeSetMicPermitted(results[Manifest.permission.RECORD_AUDIO] == true)
        frontCamera.permitted = results[Manifest.permission.CAMERA] == true
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        configureImmersive()

        dataDir = filesDir.absolutePath
        val fwDir = extractWifiFirmware(this)

        bridge = NativeBridge(this)
        bridge.nativeInit()
        bridge.bindActivity(this)

        inputState = GamePadInputState(bridge)
        hostSensors = HostSensorsController(this, bridge)
        frontCamera = FrontCameraController(this, bridge)
        usbWifi = UsbWifiController(this, bridge, fwDir) {
            runOnUiThread { statusState.value = bridge.pollStatus() }
        }

        // Sync already-granted permissions without nagging on first launch
        bridge.nativeSetMicPermitted(
            ContextCompat.checkSelfPermission(this, Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED
        )
        frontCamera.permitted =
            ContextCompat.checkSelfPermission(this, Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED

        hasFirmwareState.value = bridge.nativeHasFirmware(dataDir)
        if (hasFirmwareState.value) {
            startGamePad()
        } else {
            showSetupState.value = true
        }

        usbWifi.start()

        onBackPressedDispatcher.addCallback(this, object : OnBackPressedCallback(true) {
            override fun handleOnBackPressed() {
                if (showSetupState.value && hasFirmwareState.value) {
                    showSetupState.value = false
                } else {
                    showSheetState.value = !showSheetState.value
                }
            }
        })

        setContent {
            val ctx = LocalContext.current
            val scheme = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
                dynamicDarkColorScheme(ctx)
            } else {
                darkColorScheme()
            }
            MaterialTheme(colorScheme = scheme) {
                GamePadRootScreen()
            }
        }
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        usbWifi.scanConnected()
    }

    override fun onResume() {
        super.onResume()
        configureImmersive()
        @Suppress("DEPRECATION")
        val rot = display?.rotation ?: android.view.Surface.ROTATION_90
        hostSensors.setDisplayRotation(rot)
        frontCamera.setDisplayRotation(rot)
        hostSensors.start()
        bridge.onActivityResume()
        usbWifi.scanConnected()
    }

    override fun onPause() {
        bridge.onActivityPause()
        hostSensors.stop()
        frontCamera.stop()
        super.onPause()
    }

    override fun onDestroy() {
        frontCamera.stop()
        hostSensors.stop()
        usbWifi.stop()
        bridge.nativeStop()
        bridge.bindActivity(null)
        super.onDestroy()
    }

    override fun dispatchKeyEvent(event: KeyEvent): Boolean {
        if (event.keyCode == KeyEvent.KEYCODE_VOLUME_UP && event.action == KeyEvent.ACTION_DOWN) {
            volumeState.floatValue = (volumeState.floatValue + 0.08f).coerceIn(0f, 1f)
            bridge.nativeSetVolume((volumeState.floatValue * 255f).toInt())
            return true
        }
        if (event.keyCode == KeyEvent.KEYCODE_VOLUME_DOWN && event.action == KeyEvent.ACTION_DOWN) {
            volumeState.floatValue = (volumeState.floatValue - 0.08f).coerceIn(0f, 1f)
            bridge.nativeSetVolume((volumeState.floatValue * 255f).toInt())
            return true
        }
        if (inputState.onKeyEvent(event)) return true
        return super.dispatchKeyEvent(event)
    }

    override fun dispatchGenericMotionEvent(event: MotionEvent): Boolean {
        if (inputState.onGenericMotionEvent(event)) return true
        return super.dispatchGenericMotionEvent(event)
    }

    private fun startGamePad() {
        bridge.nativeSetVolume((volumeState.floatValue * 255f).toInt())
        bridge.nativeStart(dataDir, true)
    }

    private fun configureImmersive() {
        WindowCompat.setDecorFitsSystemWindows(window, false)
        val ctrl = WindowInsetsControllerCompat(window, window.decorView)
        ctrl.systemBarsBehavior = WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
        ctrl.hide(WindowInsetsCompat.Type.systemBars())
        // Prefer a 120 Hz display mode if the panel supports it (2x integer multiple of 60 Hz):
        // halves SurfaceFlinger queue-to-present latency (~31 ms -> ~15 ms) and halves the 59.94 vs
        // 60.13 Hz phase-beat step from 16.6 ms down to an imperceptible 8.3 ms.
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            val disp = display ?: return
            val cur = disp.mode
            val mode120 = disp.supportedModes
                .filter { it.physicalWidth == cur.physicalWidth && it.physicalHeight == cur.physicalHeight }
                .filter { it.refreshRate in 118f..122f }
                .maxByOrNull { it.refreshRate }
            if (mode120 != null) {
                window.attributes = window.attributes.apply {
                    preferredDisplayModeId = mode120.modeId
                }
            }
        }
    }

    private fun applyPreferredSurfaceRate(surface: Surface) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.R) return
        val disp = display
        val has120 = disp?.supportedModes?.any { it.refreshRate in 118f..122f } == true
        if (has120) {
            surface.setFrameRate(120f, Surface.FRAME_RATE_COMPATIBILITY_DEFAULT)
        } else {
            surface.setFrameRate(59.94f, Surface.FRAME_RATE_COMPATIBILITY_FIXED_SOURCE)
        }
    }

    @OptIn(ExperimentalMaterial3Api::class)
    @Composable
    private fun GamePadRootScreen() {
        val status by statusState
        val hasFirmware by hasFirmwareState
        var showSheet by showSheetState
        var showSetup by showSetupState
        var motionEnabled by motionEnabledState
        var touchControls by touchControlsState
        var volume by volumeState

        // 20 Hz rumble + 2 Hz host state / camera / mic sync (display blitting runs on a
        // dedicated event-driven native thread woken immediately when LVC_ publishes a frame).
        LaunchedEffect(Unit) {
            var tick = 0
            var keepScreenOn = false
            while (true) {
                if (tick % 10 == 0) {
                    @Suppress("DEPRECATION")
                    val rot = display?.rotation ?: Surface.ROTATION_90
                    hostSensors.setDisplayRotation(rot)
                    frontCamera.setDisplayRotation(rot)
                    hostSensors.syncHostPowerAndAudio()
                    val st = bridge.pollStatus()
                    statusState.value = st
                    hostSensors.setRumble(st.rumbling)
                    frontCamera.sync(st.cameraOn)
                    val wantKeepOn = (st.power == 2)
                    if (wantKeepOn != keepScreenOn) {
                        keepScreenOn = wantKeepOn
                        if (wantKeepOn) {
                            window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
                        } else {
                            window.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
                        }
                    }
                    // Request camera/mic permissions only when Wii U software actually turns them on
                    val needed = mutableListOf<String>()
                    if (st.micOn && ContextCompat.checkSelfPermission(this@MainActivity, Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
                        needed += Manifest.permission.RECORD_AUDIO
                    }
                    if (st.cameraOn && ContextCompat.checkSelfPermission(this@MainActivity, Manifest.permission.CAMERA) != PackageManager.PERMISSION_GRANTED) {
                        needed += Manifest.permission.CAMERA
                    }
                    if (needed.isNotEmpty() && !permissionRequestPending) {
                        permissionRequestPending = true
                        permissionLauncher.launch(needed.toTypedArray())
                    }
                } else {
                    hostSensors.setRumble(statusState.value.rumbling)
                }
                tick++
                delay(50L)
            }
        }

        Box(
            modifier = Modifier
                .fillMaxSize()
                .background(Color.Black),
            contentAlignment = Alignment.Center,
        ) {
            // Authentic 854x480 GamePad touchscreen surface (pure black when Standby/Off)
            GamePadSurface(
                modifier = Modifier
                    .fillMaxHeight()
                    .aspectRatio(854f / 480f),
            )

            // Optional minimal side-pillarbox touch controls when playing handheld without a controller
            if (touchControls) {
                SideTouchControls(Modifier.fillMaxSize())
            }

            // Quiet Material 3 menu button tucked into the right black margin (never covers the GamePad screen)
            IconButton(
                onClick = { showSheet = true },
                modifier = Modifier
                    .align(Alignment.TopEnd)
                    .padding(12.dp),
                colors = IconButtonDefaults.iconButtonColors(
                    containerColor = MaterialTheme.colorScheme.surfaceContainerHigh.copy(alpha = 0.55f),
                    contentColor = MaterialTheme.colorScheme.onSurfaceVariant,
                ),
            ) {
                Icon(Icons.Rounded.Tune, contentDescription = "Controls")
            }
        }

        if (showSheet) {
            val sheetState = rememberModalBottomSheetState(skipPartiallyExpanded = true)
            ModalBottomSheet(
                onDismissRequest = { showSheet = false },
                sheetState = sheetState,
            ) {
                Column(
                    modifier = Modifier
                        .fillMaxWidth()
                        .verticalScroll(rememberScrollState())
                        .padding(horizontal = 20.dp)
                        .padding(bottom = 28.dp),
                ) {
                    // The 3 real physical GamePad buttons
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.spacedBy(12.dp),
                    ) {
                        FilledTonalButton(
                            onClick = {
                                bridge.nativePressPower()
                                showSheet = false
                            },
                            enabled = hasFirmware,
                            modifier = Modifier.weight(1f),
                        ) {
                            Icon(Icons.Rounded.PowerSettingsNew, contentDescription = null, modifier = Modifier.size(18.dp))
                            Spacer(Modifier.width(8.dp))
                            Text("Power")
                        }
                        FilledTonalButton(
                            onClick = {
                                bridge.nativePressSync()
                                showSheet = false
                            },
                            enabled = hasFirmware,
                            modifier = Modifier.weight(1f),
                        ) {
                            Icon(Icons.Rounded.Sync, contentDescription = null, modifier = Modifier.size(18.dp))
                            Spacer(Modifier.width(8.dp))
                            Text("Sync")
                        }
                        FilledTonalButton(
                            onClick = {
                                bridge.nativePressTv()
                                showSheet = false
                            },
                            enabled = hasFirmware,
                            modifier = Modifier.weight(1f),
                        ) {
                            Icon(Icons.Rounded.Tv, contentDescription = null, modifier = Modifier.size(18.dp))
                            Spacer(Modifier.width(8.dp))
                            Text("TV")
                        }
                    }

                    Spacer(Modifier.height(16.dp))
                    HorizontalDivider()

                    // Wireless adapter status
                    val wifiSummary = when {
                        status.wifiLinked -> "${status.wifiAdapter} · Ch ${status.wifiChannel}"
                        status.wifiActive && status.wakeListening -> "${status.wifiAdapter} · Standby (Ch ${status.wakeChannel})"
                        status.wifiActive -> status.wifiAdapter.ifEmpty { "Ready" }
                        status.wifiError.isNotEmpty() -> status.wifiError
                        else -> "Not connected"
                    }
                    val transparentItem = ListItemDefaults.colors(containerColor = Color.Transparent)

                    ListItem(
                        colors = transparentItem,
                        headlineContent = { Text("Wireless") },
                        supportingContent = { Text(wifiSummary) },
                        trailingContent = {
                            if (!status.wifiActive) {
                                TextButton(onClick = { usbWifi.scanConnected() }) {
                                    Text("Connect")
                                }
                            }
                        },
                    )

                    // Volume slider
                    ListItem(
                        colors = transparentItem,
                        headlineContent = { Text("Volume") },
                        supportingContent = {
                            Slider(
                                value = volume,
                                onValueChange = {
                                    volume = it
                                    bridge.nativeSetVolume((it * 255f).toInt())
                                },
                            )
                        },
                    )

                    // Built-in peripherals
                    val nfcSummary = when {
                        !bridge.hasNfc -> "Unavailable"
                        !bridge.nfcEnabled -> "Off in Android Settings"
                        status.nfcDiscovering -> "Scanning"
                        else -> "Ready"
                    }
                    ListItem(
                        colors = transparentItem,
                        headlineContent = { Text("NFC") },
                        trailingContent = { Text(nfcSummary, color = MaterialTheme.colorScheme.onSurfaceVariant) },
                    )
                    ListItem(
                        colors = transparentItem,
                        headlineContent = { Text("Infrared") },
                        trailingContent = {
                            Text(
                                if (bridge.hasIrBlaster) "Ready" else "Unavailable",
                                color = MaterialTheme.colorScheme.onSurfaceVariant,
                            )
                        },
                    )
                    ListItem(
                        colors = transparentItem,
                        headlineContent = { Text("Motion") },
                        trailingContent = {
                            Switch(
                                checked = motionEnabled,
                                onCheckedChange = {
                                    motionEnabled = it
                                    hostSensors.motionEnabled = it
                                },
                            )
                        },
                    )
                    ListItem(
                        colors = transparentItem,
                        headlineContent = { Text("Touch Controls") },
                        trailingContent = {
                            Switch(
                                checked = touchControls,
                                onCheckedChange = { touchControls = it },
                            )
                        },
                    )

                    HorizontalDivider()
                    ListItem(
                        colors = transparentItem,
                        headlineContent = { Text("Firmware") },
                        trailingContent = {
                            TextButton(onClick = {
                                showSheet = false
                                showSetup = true
                            }) {
                                Text(if (hasFirmware) "Reinstall" else "Download")
                            }
                        },
                    )
                }
            }
        }

        if (showSetup) {
            FirmwareDownloadSheet(
                canDismiss = hasFirmware,
                onDismiss = { showSetup = false },
                onInstalled = {
                    hasFirmwareState.value = true
                    showSetup = false
                    bridge.nativeStop()
                    startGamePad()
                },
            )
        }
    }

    @SuppressLint("ClickableViewAccessibility")
    @Composable
    private fun GamePadSurface(modifier: Modifier) {
        AndroidView(
            modifier = modifier,
            factory = { ctx ->
                SurfaceView(ctx).apply {
                    holder.addCallback(object : SurfaceHolder.Callback {
                        override fun surfaceCreated(h: SurfaceHolder) {
                            applyPreferredSurfaceRate(h.surface)
                            bridge.nativeSetSurface(h.surface)
                        }
                        override fun surfaceChanged(h: SurfaceHolder, format: Int, w: Int, hgt: Int) {
                            applyPreferredSurfaceRate(h.surface)
                            bridge.nativeSetSurface(h.surface)
                        }
                        override fun surfaceDestroyed(h: SurfaceHolder) {
                            bridge.nativeSetSurface(null)
                        }
                    })
                    setOnTouchListener { v, ev ->
                        val w = v.width.coerceAtLeast(1)
                        val h = v.height.coerceAtLeast(1)
                        val x = ((ev.x / w) * 854f).toInt().coerceIn(0, 853)
                        val y = ((ev.y / h) * 480f).toInt().coerceIn(0, 479)
                        when (ev.actionMasked) {
                            MotionEvent.ACTION_DOWN, MotionEvent.ACTION_MOVE -> {
                                inputState.setScreenTouch(true, x, y)
                                true
                            }
                            MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> {
                                inputState.setScreenTouch(false, x, y)
                                true
                            }
                            else -> false
                        }
                    }
                }
            },
        )
    }

    @Composable
    private fun SideTouchControls(modifier: Modifier) {
        Box(modifier = modifier.padding(horizontal = 10.dp, vertical = 18.dp)) {
            // Left column: D-Pad + L / ZL / Minus
            Column(
                modifier = Modifier.align(Alignment.CenterStart),
                horizontalAlignment = Alignment.CenterHorizontally,
                verticalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                    PadButton("ZL", GamePadButtons.ZL)
                    PadButton("L", GamePadButtons.L)
                }
                PadButton("▲", GamePadButtons.UP)
                Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                    PadButton("◀", GamePadButtons.LEFT)
                    PadButton("▶", GamePadButtons.RIGHT)
                }
                PadButton("▼", GamePadButtons.DOWN)
                PadButton("−", GamePadButtons.MINUS)
            }

            // Right column: R / ZR + ABXY + Plus / Home
            Column(
                modifier = Modifier.align(Alignment.CenterEnd),
                horizontalAlignment = Alignment.CenterHorizontally,
                verticalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                    PadButton("R", GamePadButtons.R)
                    PadButton("ZR", GamePadButtons.ZR)
                }
                PadButton("X", GamePadButtons.X)
                Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                    PadButton("Y", GamePadButtons.Y)
                    PadButton("A", GamePadButtons.A)
                }
                PadButton("B", GamePadButtons.B)
                Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                    PadButton("+", GamePadButtons.PLUS)
                    PadButton("⌂", GamePadButtons.HOME)
                }
            }
        }
    }

    @Composable
    private fun PadButton(label: String, mask: Int) {
        var pressed by remember { mutableStateOf(false) }
        Box(
            modifier = Modifier
                .size(44.dp)
                .clip(CircleShape)
                .background(
                    if (pressed) MaterialTheme.colorScheme.primaryContainer
                    else MaterialTheme.colorScheme.surfaceContainerHigh.copy(alpha = 0.72f)
                )
                .pointerInput(mask) {
                    awaitEachGesture {
                        awaitFirstDown(requireUnconsumed = false)
                        pressed = true
                        inputState.setTouchButton(mask, true)
                        waitForUpOrCancellation()
                        pressed = false
                        inputState.setTouchButton(mask, false)
                    }
                },
            contentAlignment = Alignment.Center,
        ) {
            Text(
                label,
                style = MaterialTheme.typography.labelLarge,
                color = if (pressed) MaterialTheme.colorScheme.onPrimaryContainer
                else MaterialTheme.colorScheme.onSurface,
            )
        }
    }

    @OptIn(ExperimentalMaterial3Api::class)
    @Composable
    private fun FirmwareDownloadSheet(
        canDismiss: Boolean,
        onDismiss: () -> Unit,
        onInstalled: () -> Unit,
    ) {
        var regionIdx by remember { mutableIntStateOf(0) }
        var keyHex by remember { mutableStateOf("") }
        var busy by remember { mutableStateOf(false) }
        var progress by remember { mutableFloatStateOf(0f) }
        var detail by remember { mutableStateOf("") }
        var error by remember { mutableStateOf<String?>(null) }

        val regions = listOf("USA", "EUR", "JPN")

        Box(
            modifier = Modifier
                .fillMaxSize()
                .background(Color.Black.copy(alpha = 0.75f)),
            contentAlignment = Alignment.Center,
        ) {
            Surface(
                shape = MaterialTheme.shapes.extraLarge,
                tonalElevation = 6.dp,
                modifier = Modifier
                    .width(460.dp)
                    .padding(20.dp),
            ) {
                Column(
                    modifier = Modifier.padding(24.dp),
                    verticalArrangement = Arrangement.spacedBy(16.dp),
                ) {
                    Text("Download Firmware", style = MaterialTheme.typography.headlineSmall)

                    SingleChoiceSegmentedButtonRow(modifier = Modifier.fillMaxWidth()) {
                        regions.forEachIndexed { idx, label ->
                            SegmentedButton(
                                selected = regionIdx == idx,
                                onClick = { regionIdx = idx },
                                enabled = !busy,
                                shape = SegmentedButtonDefaults.itemShape(idx, regions.size),
                            ) {
                                Text(label)
                            }
                        }
                    }

                    OutlinedTextField(
                        value = keyHex,
                        onValueChange = { keyHex = it.trim() },
                        label = { Text("Wii U Common Key") },
                        singleLine = true,
                        enabled = !busy,
                        textStyle = MaterialTheme.typography.bodyMedium.copy(fontFamily = FontFamily.Monospace),
                        modifier = Modifier.fillMaxWidth(),
                    )

                    if (busy) {
                        LinearProgressIndicator(
                            progress = { progress.coerceIn(0f, 1f) },
                            modifier = Modifier.fillMaxWidth(),
                        )
                        if (detail.isNotEmpty()) {
                            Text(detail, style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
                        }
                    }

                    if (error != null) {
                        Text(error!!, style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.error)
                    }

                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.End,
                    ) {
                        if (canDismiss || busy) {
                            TextButton(onClick = {
                                if (busy) bridge.nativeCancelDownload() else onDismiss()
                            }) {
                                Text("Cancel")
                            }
                            Spacer(Modifier.width(8.dp))
                        }
                        Button(
                            enabled = !busy && keyHex.length >= 32,
                            onClick = {
                                busy = true
                                error = null
                                progress = 0f
                                detail = ""
                                bridge.onProvisionProgressCb = { frac, stage, det ->
                                    runOnUiThread {
                                        progress = frac
                                        detail = if (det.isNotEmpty()) det else stage
                                    }
                                }
                            },
                        ) {
                            Text("Download")
                        }
                    }

                    LaunchedEffect(busy) {
                        if (!busy) return@LaunchedEffect
                        val err = withContext(Dispatchers.IO) {
                            bridge.nativeDownloadFirmware(dataDir, regionIdx, keyHex)
                        }
                        busy = false
                        if (err == null) {
                            onInstalled()
                        } else {
                            error = err
                        }
                    }
                }
            }
        }
    }
}
