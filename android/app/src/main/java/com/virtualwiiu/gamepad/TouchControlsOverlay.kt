package com.virtualwiiu.gamepad

import android.view.HapticFeedbackConstants
import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.snap
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.displayCutout
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.GenericShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.Home
import androidx.compose.material.icons.rounded.PowerSettingsNew
import androidx.compose.material.icons.rounded.Tune
import androidx.compose.material3.Icon
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.draw.scale
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Rect
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.drawscope.scale
import androidx.compose.ui.input.pointer.PointerInputChange
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalLayoutDirection
import androidx.compose.ui.platform.LocalView
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.onClick
import androidx.compose.ui.semantics.role
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.IntSize
import androidx.compose.ui.unit.LayoutDirection
import androidx.compose.ui.unit.dp
import kotlin.math.abs
import kotlin.math.min
import kotlin.math.sqrt

private const val DPAD_MASK =
    GamePadButtons.UP or GamePadButtons.DOWN or GamePadButtons.LEFT or GamePadButtons.RIGHT
private const val ABXY_MASK =
    GamePadButtons.A or GamePadButtons.B or GamePadButtons.X or GamePadButtons.Y

private val shell = Brush.verticalGradient(
    0f to Color(0xFF282A2E), 0.13f to Color(0xFF191B1E),
    0.62f to Color(0xFF101114), 1f to Color(0xFF08090B),
)
private val rim = Brush.verticalGradient(listOf(Color(0xFF858990), Color(0xFF42454B), Color(0xFF272A30)))
private val molded = Brush.verticalGradient(
    0f to Color(0xFF52555B), 0.16f to Color(0xFF36393E),
    0.58f to Color(0xFF222428), 1f to Color(0xFF17191D),
)
private val gloss = Brush.verticalGradient(
    0f to Color(0xFF696D73), 0.22f to Color(0xFF3C4046),
    0.55f to Color(0xFF1B1D21), 0.86f to Color(0xFF111215), 1f to Color(0xFF292C30),
)
private val recess = Brush.verticalGradient(listOf(Color(0xFF030405), Color(0xFF373A3F)))
private val homeRingUnlit = Color(0xFF747474)
private val homeBlueLit = Color(0xFF22C3FF)
private val tvCyan = Color(0xFF5EC6FF)
private val powerRed = Color(0xFFF23E35)
private val silkscreenWhite = Color(0xFFE5E8EE)
private val depressed = Brush.verticalGradient(
    0f to Color(0xFF080808), 0.4f to Color(0xFF161616), 1f to Color(0xFF282828),
)

private class OverlayStyle(opacity: Float, val enabled: Boolean) {
    // Fade each finished control as a unit so its layers retain their contrast.
    val alpha = sqrt(opacity.coerceIn(0.15f, 1f))
    val idleInk = Color(0xFFF5F6FA)
    val activeInk = Color(0xFFCCCCCC)
}

private fun Modifier.cap(shape: RoundedCornerShape, pressed: Boolean, face: Brush = molded) =
    background(Color.Black, shape)
        .scale(if (pressed) 0.95f else 1f)
        .padding(1.15.dp)
        .background(if (pressed) depressed else face, shape)
        .border(0.85.dp, if (pressed) recess else rim, shape)

// Extend the surround into the reserved gutter. Never clip the SurfaceView or its input layer.
private fun Modifier.bezel(gutter: Dp) = drawBehind {
    val edge = gutter.toPx()
    fun step(depth: Float, brush: Brush) {
        val d = depth * edge
        drawRoundRect(brush, Offset(-d, -d), Size(size.width + 2 * d, size.height + 2 * d), CornerRadius(d))
    }
    step(1f, recess)
    step(0.84f, Brush.verticalGradient(listOf(Color(0xFF494949), Color(0xFF242424))))
    step(0.52f, Brush.verticalGradient(listOf(Color.Black, Color(0xFF101010))))
    drawRect(Color.Black)
}

@Composable
private fun CameraBar(height: Dp, alpha: Float) {
    Canvas(Modifier.size(height * 8.4f, height).alpha(alpha)) {
        val h = size.height
        val radius = CornerRadius(h / 2)
        drawRoundRect(recess, cornerRadius = radius)
        val inset = h * 0.06f
        drawRoundRect(
            Brush.verticalGradient(
                0f to Color.Black, 0.35f to Color(0xFF101010),
                0.85f to Color(0xFF212121), 1f to Color.Black,
            ),
            Offset(inset, inset), Size(size.width - 2 * inset, h - 2 * inset), radius,
        )
        drawCircle(Color.Black, h * 0.43f)
        drawCircle(rim, h * 0.36f)
        drawCircle(Color(0xFF161616), h * 0.29f)
        drawCircle(recess, h * 0.23f)
        drawCircle(Color.Black, h * 0.14f)
        drawCircle(Color.White.copy(alpha = 0.68f), h * 0.055f, center - Offset(h * 0.09f, h * 0.1f))
    }
}

@Composable
private fun NfcMark(unit: Dp, alpha: Float) {
    Canvas(Modifier.size(unit * 34f, unit * 23f).alpha(alpha)) {
        val d = size.width / 60f
        val stroke = Stroke(2.4f * d, cap = StrokeCap.Round)
        drawRoundRect(silkscreenWhite, Offset(2 * d, 7 * d), Size(50 * d, 31 * d), CornerRadius(4 * d), style = stroke)
        drawPath(
            Path().apply {
                moveTo(6 * d, 2 * d)
                lineTo(49 * d, 2 * d)
                quadraticTo(58 * d, 2 * d, 58 * d, 11 * d)
                lineTo(58 * d, 34 * d)
            },
            silkscreenWhite, style = Stroke(1.6f * d, cap = StrokeCap.Round),
        )
    }
}

@Composable
private fun SpeakerSlot(unit: Dp, alpha: Float) {
    Canvas(Modifier.size(unit * 17f, unit * 8f).alpha(alpha)) {
        val h = size.height
        val inset = h * 0.12f
        drawRoundRect(recess, cornerRadius = CornerRadius(h / 2))
        drawRoundRect(Color.Black, Offset(inset, inset), Size(size.width - inset * 2, h - inset * 2), CornerRadius(h / 2))
        val pitch = size.width / 14f
        for (row in -1..1) {
            for (col in -5..5) {
                val point = center + Offset((col + 0.5f * abs(row)) * pitch, row * pitch)
                drawCircle(Color(0xFF404040), pitch * 0.29f, point)
            }
        }
    }
}

@Composable
private fun BezelCell(unit: Dp, alpha: Float, label: String = "", content: @Composable () -> Unit) {
    Column(Modifier.width(unit * 42f), horizontalAlignment = Alignment.CenterHorizontally) {
        Box(Modifier.height(unit * 30f), contentAlignment = Alignment.Center) { content() }
        if (label.isNotEmpty()) SilkscreenLabel(label, unit, alpha)
    }
}

/**
 * Full-screen layout container for the GamePad screen and optional on-screen controls:
 * - When [showControls] is false: full-height 854x480 screen with a single quiet top-right Controls button.
 * - When [showControls] is true: shrinks the 854x480 screen just enough so EVERY pixel of the
 *   Wii U touchscreen (all 4 corners, top bar, and bottom dock) is 100% unobstructed and tappable,
 *   while keeping the left/right control columns compact so the screen stays as large as possible.
 */
@Composable
fun GamePadViewport(
    inputState: GamePadInputState,
    showControls: Boolean,
    onOpenMenu: () -> Unit,
    onPressTv: () -> Unit,
    onPressPower: () -> Unit,
    modifier: Modifier = Modifier,
    opacity: Float = 0.42f,
    acceptTouch: Boolean = true,
    homeLed: Float = 0f,
    batteryLed: Int = 0,
    screenContent: @Composable (Modifier) -> Unit,
) {
    val style = remember(opacity, acceptTouch) { OverlayStyle(opacity, acceptTouch) }
    val density = LocalDensity.current
    val cutout = WindowInsets.displayCutout
    // Static hardware cutout clearance only — never reacts to transient status/nav bars or modal sheets,
    // so controls and video never rescale or tween when opening the Controls sheet or swiping system bars.
    val leftPad = with(density) { maxOf(cutout.getLeft(this, LayoutDirection.Ltr).toDp() + 6.dp, 14.dp) }
    val rightPad = with(density) { maxOf(cutout.getRight(this, LayoutDirection.Ltr).toDp() + 6.dp, 14.dp) }
    val topPad = with(density) {
        val inset = cutout.getTop(this).toDp()
        if (showControls) inset + 4.dp else maxOf(inset + 6.dp, 10.dp)
    }
    val bottomPad = with(density) { cutout.getBottom(this).toDp() + 5.dp }

    CompositionLocalProvider(LocalLayoutDirection provides LayoutDirection.Ltr) {
        if (!showControls) {
            Box(
                modifier
                    .fillMaxSize()
                    .background(Color.Black),
                contentAlignment = Alignment.Center,
            ) {
                screenContent(
                    Modifier
                        .fillMaxHeight()
                        .aspectRatio(854f / 480f),
                )
                OverlayButton(
                    label = "Controls",
                    width = 40.dp,
                    height = 32.dp,
                    shape = RoundedCornerShape(50),
                    style = style,
                    modifier = Modifier
                        .align(Alignment.TopEnd)
                        .padding(top = topPad, end = rightPad),
                    onClick = onOpenMenu,
                )
            }
            return@CompositionLocalProvider
        }

        BoxWithConstraints(
            modifier
                .fillMaxSize()
                .background(shell)
                .padding(start = leftPad, end = rightPad, top = topPad, bottom = bottomPad),
        ) {
            // Compact proportional unit so side columns stay slim (~106 dp on a typical phone)
            // and the unobstructed 854x480 touchscreen gets maximum area.
            val u = minOf(maxHeight / 344f, maxWidth / 640f, 1.25.dp)
            val colW = u * 106f
            val triggerW = u * 62f
            val triggerH = u * 24f
            val stickSize = u * 76f
            val dpadSize = u * 94f
            val abxySize = u * 96f
            val bezelBtn = u * 24f
            val homeSize = u * 29f
            val bezelRowH = u * 41f
            val cameraH = minOf(u * 11f, 13.dp)
            val cameraGap = u * 8f
            val bottomGap = u * 10f
            val gutter = u * 5f
            val aspect = 854f / 480f
            // Leave two units for independent pixel rounding of the five stacked children.
            val screenWidth = minOf(
                maxWidth - (colW + gutter) * 2f,
                (maxHeight - cameraH - cameraGap - bottomGap - bezelRowH - u * 2f) * aspect,
            )
            val groupGap = u * 7f

            Row(
                modifier = Modifier.fillMaxSize(),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                // ---- LEFT COLUMN: Compact upper-aligned L/ZL -> Left Stick -> Cross D-Pad ----
                Column(
                    modifier = Modifier
                        .width(colW)
                        .fillMaxHeight(),
                    horizontalAlignment = Alignment.CenterHorizontally,
                    verticalArrangement = Arrangement.Top,
                ) {
                    Column(
                        horizontalAlignment = Alignment.CenterHorizontally,
                        verticalArrangement = Arrangement.spacedBy(u * 4f),
                    ) {
                        OverlayButton(
                            label = "L",
                            width = triggerW,
                            height = triggerH,
                            shape = RoundedCornerShape(8.dp),
                            style = style,
                            onChange = { inputState.setTouchButton(GamePadButtons.L, it) },
                        )
                        OverlayButton(
                            label = "ZL",
                            width = triggerW,
                            height = triggerH,
                            shape = RoundedCornerShape(8.dp),
                            style = style,
                            onChange = { inputState.setTouchButton(GamePadButtons.ZL, it) },
                        )
                    }

                    Spacer(Modifier.height(groupGap))

                    AnalogStickPad(
                        size = stickSize,
                        style = style,
                        onMove = { x, y -> inputState.setTouchLeftStick(x, y) },
                        onClickChange = inputState::setTouchL3,
                    )

                    Spacer(Modifier.height(groupGap))

                    UnifiedDPad(
                        size = dpadSize,
                        style = style,
                        onMaskChange = { inputState.setTouchButtonGroup(DPAD_MASK, it) },
                    )
                    Spacer(Modifier.height(u * 26f))
                    NfcMark(u, style.alpha)
                }

                // ---- CENTER: 100% Unobstructed 854x480 Screen + Authentic Wii U Bottom Bezel ----
                Column(
                    modifier = Modifier
                        .weight(1f)
                        .fillMaxHeight(),
                    horizontalAlignment = Alignment.CenterHorizontally,
                    verticalArrangement = Arrangement.Center,
                ) {
                    CameraBar(cameraH, style.alpha)
                    Spacer(Modifier.height(cameraGap))
                    Box(
                        Modifier
                            .width(screenWidth)
                            .aspectRatio(aspect)
                            .bezel(gutter),
                    ) {
                        screenContent(Modifier.fillMaxSize())
                    }

                    Spacer(Modifier.height(bottomGap))
                    Box(Modifier.width(screenWidth).height(bezelRowH)) {
                        Row(Modifier.align(Alignment.TopStart)) {
                            BezelCell(u, style.alpha) { SpeakerSlot(u, style.alpha) }
                            BezelCell(u, style.alpha) {
                                OverlayButton("Controls", bezelBtn, bezelBtn, CircleShape, style, onClick = onOpenMenu)
                            }
                        }
                        // Balance MIC with an empty cell so HOME stays on the camera axis.
                        Row(Modifier.align(Alignment.TopCenter).padding(end = u * 42f)) {
                            BezelCell(u, style.alpha, "MIC") {
                                Canvas(Modifier.size(u * 4f).alpha(style.alpha)) {
                                    drawCircle(recess)
                                    drawCircle(Color.Black, size.minDimension * 0.34f)
                                }
                            }
                            BezelCell(u, style.alpha, "HOME") {
                                OverlayButton(
                                    "HOME", homeSize, homeSize, CircleShape, style, homeLed = homeLed,
                                    onChange = { inputState.setTouchButton(GamePadButtons.HOME, it) },
                                )
                            }
                        }
                        Row(Modifier.align(Alignment.TopEnd)) {
                            BezelCell(u, style.alpha, "BATTERY") {
                                BatteryLedIndicator(batteryLed, u, style.alpha)
                            }
                            BezelCell(u, style.alpha, "CONTROL") {
                                OverlayButton(
                                    "TV", u * 27f, u * 22f, RoundedCornerShape(5.dp), style,
                                    glyphTint = tvCyan, onClick = onPressTv,
                                )
                            }
                            BezelCell(u, style.alpha, "POWER") {
                                OverlayButton(
                                    "Power", bezelBtn, bezelBtn, CircleShape, style,
                                    glyphTint = powerRed, onClick = onPressPower,
                                )
                            }
                            BezelCell(u, style.alpha) { SpeakerSlot(u, style.alpha) }
                        }
                    }
                }

                // ---- RIGHT COLUMN: R/ZR -> Right Stick -> ABXY -> + (START) above - (SELECT) ----
                Column(
                    modifier = Modifier
                        .width(colW)
                        .fillMaxHeight(),
                    horizontalAlignment = Alignment.CenterHorizontally,
                    verticalArrangement = Arrangement.Top,
                ) {
                    Column(
                        horizontalAlignment = Alignment.CenterHorizontally,
                        verticalArrangement = Arrangement.spacedBy(u * 4f),
                    ) {
                        OverlayButton(
                            label = "R",
                            width = triggerW,
                            height = triggerH,
                            shape = RoundedCornerShape(8.dp),
                            style = style,
                            onChange = { inputState.setTouchButton(GamePadButtons.R, it) },
                        )
                        OverlayButton(
                            label = "ZR",
                            width = triggerW,
                            height = triggerH,
                            shape = RoundedCornerShape(8.dp),
                            style = style,
                            onChange = { inputState.setTouchButton(GamePadButtons.ZR, it) },
                        )
                    }

                    Spacer(Modifier.height(groupGap))

                    AnalogStickPad(
                        size = stickSize,
                        style = style,
                        onMove = { x, y -> inputState.setTouchRightStick(x, y) },
                        onClickChange = inputState::setTouchR3,
                    )

                    Spacer(Modifier.height(groupGap))

                    AbxyDiamondPad(
                        size = abxySize,
                        style = style,
                        onMaskChange = { inputState.setTouchButtonGroup(ABXY_MASK, it) },
                    )

                    Spacer(Modifier.height(u * 7f))

                    // Authentic Wii U GamePad placement: + (START) stacked above - (SELECT)
                    // slightly offset inward toward the screen edge, with crisp white labels below.
                    Column(
                        modifier = Modifier.padding(end = u * 16f),
                        horizontalAlignment = Alignment.CenterHorizontally,
                        verticalArrangement = Arrangement.spacedBy(u * 8f),
                    ) {
                        Column(
                            horizontalAlignment = Alignment.CenterHorizontally,
                            verticalArrangement = Arrangement.spacedBy(u * 3.5f),
                        ) {
                            OverlayButton(
                                label = "+",
                                width = u * 22f,
                                height = u * 22f,
                                shape = CircleShape,
                                style = style,
                                onChange = { inputState.setTouchButton(GamePadButtons.PLUS, it) },
                            )
                            SilkscreenLabel("START", u, style.alpha)
                        }
                        Column(
                            horizontalAlignment = Alignment.CenterHorizontally,
                            verticalArrangement = Arrangement.spacedBy(u * 3.5f),
                        ) {
                            OverlayButton(
                                label = "−",
                                width = u * 22f,
                                height = u * 22f,
                                shape = CircleShape,
                                style = style,
                                onChange = { inputState.setTouchButton(GamePadButtons.MINUS, it) },
                            )
                            SilkscreenLabel("SELECT", u, style.alpha)
                        }
                    }
                }
            }
        }
    }
}

private fun Modifier.contacts(
    enabled: Boolean,
    key: Any,
    onRelease: () -> Unit,
    onEvent: (IntSize, List<PointerInputChange>) -> Unit,
): Modifier = if (!enabled) this else pointerInput(key) {
    try {
        awaitPointerEventScope {
            while (true) {
                val changes = awaitPointerEvent().changes
                onEvent(size, changes)
                changes.forEach { it.consume() }
            }
        }
    } finally {
        onRelease()
    }
}

@Composable
private fun SilkscreenLabel(text: String, unit: Dp, alpha: Float) {
    Text(
        text = text,
        color = silkscreenWhite.copy(alpha = alpha),
        fontSize = with(LocalDensity.current) { (unit * 6.8f).toSp() },
        fontWeight = FontWeight.Medium,
        letterSpacing = with(LocalDensity.current) { (unit * 0.22f).toSp() },
        lineHeight = with(LocalDensity.current) { (unit * 8f).toSp() },
        maxLines = 1,
    )
}

/**
 * Authentic Wii U GamePad tri-color BATTERY indicator LED driven directly by our emulated STM8 UIC:
 * 0 = Off (unlit dark diffuser)
 * 1 = Solid Blue (on, healthy battery)
 * 2 = Slow-blinking Blue (on, display turned off via UIC 0x11)
 * 3 = Solid Red (on, low battery)
 * 4 = Flashing Red (on, critically low battery)
 * 5 = Solid Amber/Orange (actively charging)
 */
@Composable
private fun BatteryLedIndicator(mode: Int, unit: Dp, alpha: Float) {
    val blink = if (mode == 2 || mode == 4) {
        val transition = rememberInfiniteTransition(label = "BatteryLedBlink")
        val duration = if (mode == 2) 1000 else 380
        transition.animateFloat(
            initialValue = 0.15f,
            targetValue = 1f,
            animationSpec = infiniteRepeatable(
                animation = tween(durationMillis = duration, easing = LinearEasing),
                repeatMode = RepeatMode.Reverse,
            ),
            label = "BatteryLedPulse",
        ).value
    } else {
        1f
    }

    val ledColor = when (mode) {
        1, 2 -> Color(0xFF1AA8FF) // Wii U Blue (PE1)
        3, 4 -> Color(0xFFFF2B20) // Wii U Low-Battery Red (PE2)
        5 -> Color(0xFFFF8C00)    // Wii U Charging Amber (PB2)
        else -> Color.Transparent
    }
    val lit = mode != 0
    val ledIntensity = if (lit) blink else 0f

    Canvas(
        modifier = Modifier
            .size(unit * 14f)
            .alpha(if (lit) 1f else alpha),
    ) {
        val dotR = size.minDimension * 0.23f
        if (lit && ledIntensity > 0.05f) {
            // Soft LED diffuser bloom
            drawCircle(
                brush = Brush.radialGradient(
                    colors = listOf(
                        ledColor.copy(alpha = 0.72f * ledIntensity),
                        ledColor.copy(alpha = 0.20f * ledIntensity),
                        Color.Transparent,
                    ),
                    center = center,
                    radius = size.minDimension * 0.62f,
                ),
                radius = size.minDimension * 0.62f,
                center = center,
            )
        }
        // Recessed dark diffuser bezel + LED core
        drawCircle(Color(0xFF0A0B0D), dotR + 1.dp.toPx(), center)
        drawCircle(
            color = if (lit) ledColor.copy(alpha = (0.25f + 0.75f * ledIntensity).coerceIn(0f, 1f))
            else Color(0xFF343840),
            radius = dotR,
            center = center,
        )
        if (lit && ledIntensity > 0.5f) {
            drawCircle(
                color = Color.White.copy(alpha = 0.45f * ledIntensity),
                radius = dotR * 0.42f,
                center = center - Offset(dotR * 0.18f, dotR * 0.18f),
            )
        }
    }
}

@Composable
private fun OverlayButton(
    label: String,
    width: Dp,
    height: Dp,
    shape: RoundedCornerShape,
    style: OverlayStyle,
    modifier: Modifier = Modifier,
    glyphTint: Color? = null,
    homeLed: Float = 0f,
    onClick: (() -> Unit)? = null,
    onChange: (Boolean) -> Unit = {},
) {
    val view = LocalView.current
    var pressed by remember { mutableStateOf(false) }
    val clampedHome = homeLed.coerceIn(0f, 1f)
    fun update(down: Boolean) {
        if (pressed == down) return
        pressed = down
        onChange(down)
        if (down) view.performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP)
    }
    Box(
        modifier
            .size(width, height)
            .alpha(if (label == "HOME" && clampedHome > 0.05f) 1f else style.alpha)
            .then(
                if (label == "HOME" && clampedHome > 0.02f) {
                    Modifier.drawBehind {
                        // Live firmware-driven HOME notification blue LED bloom
                        drawCircle(
                            brush = Brush.radialGradient(
                                colors = listOf(
                                    homeBlueLit.copy(alpha = 0.55f * clampedHome),
                                    homeBlueLit.copy(alpha = 0.18f * clampedHome),
                                    Color.Transparent,
                                ),
                                center = center,
                                radius = size.minDimension * 0.66f,
                            ),
                            radius = size.minDimension * 0.66f,
                            center = center,
                        )
                    }
                } else Modifier,
            )
            .semantics(mergeDescendants = true) {
                role = Role.Button
                if (onClick != null) onClick {
                    onClick.invoke()
                    true
                }
            }
            .contacts(style.enabled, label, { update(false) }) { bounds, changes ->
                val held = changes.any { it.pressed }
                if (pressed && !held && changes.any {
                        !it.isConsumed && it.previousPressed &&
                            it.position.x in 0f..bounds.width.toFloat() &&
                            it.position.y in 0f..bounds.height.toFloat()
                    }
                ) onClick?.invoke()
                update(held)
            }
            .cap(shape, pressed)
            .then(
                if (label == "HOME") {
                    val ringColor = Color(
                        red = homeRingUnlit.red + (homeBlueLit.red - homeRingUnlit.red) * clampedHome,
                        green = homeRingUnlit.green + (homeBlueLit.green - homeRingUnlit.green) * clampedHome,
                        blue = homeRingUnlit.blue + (homeBlueLit.blue - homeRingUnlit.blue) * clampedHome,
                        alpha = 0.85f + 0.15f * clampedHome,
                    )
                    Modifier.border(if (clampedHome > 0.05f) 2.dp else 1.35.dp, ringColor, CircleShape)
                } else Modifier,
            ),
        contentAlignment = Alignment.Center,
    ) {
        val ink = glyphTint ?: if (pressed) style.activeInk else style.idleInk
        if (label == "Controls" || label == "HOME" || label == "Power") {
            val icon = when (label) {
                "HOME" -> Icons.Rounded.Home
                "Power" -> Icons.Rounded.PowerSettingsNew
                else -> Icons.Rounded.Tune
            }
            Icon(
                icon,
                contentDescription = label,
                tint = ink,
                modifier = Modifier.size(height * 0.62f),
            )
        } else {
            val font = height * (if (label == "+" || label == "−") 0.64f else 0.48f)
            Text(
                label,
                color = ink,
                fontWeight = FontWeight.Bold,
                fontSize = with(LocalDensity.current) { font.toSp() },
                maxLines = 1,
            )
        }
    }
}

@Composable
private fun AnalogStickPad(
    size: Dp,
    style: OverlayStyle,
    modifier: Modifier = Modifier,
    onMove: (Float, Float) -> Unit,
    onClickChange: (Boolean) -> Unit = {},
) {
    val view = LocalView.current
    var owner by remember { mutableStateOf<Long?>(null) }
    var origin by remember { mutableStateOf(Offset.Zero) }
    var axis by remember { mutableStateOf(Offset.Zero) }
    var lastTapMs by remember(style.enabled) { mutableLongStateOf(0L) }
    var tapStart by remember { mutableLongStateOf(0L) }
    var stickClicked by remember { mutableStateOf(false) }
    val active = owner != null
    val springBack by animateFloatAsState(
        if (active) 1f else 0f, if (active) snap() else tween(110), label = "Stick return",
    )
    fun release() {
        if (owner != null) onMove(0f, 0f)
        if (stickClicked) {
            stickClicked = false
            onClickChange(false)
        }
        owner = null
    }
    Canvas(
        modifier
            .size(size)
            .alpha(style.alpha)
            .clip(CircleShape)
            .contacts(style.enabled, Unit, ::release) { bounds, changes ->
                val finger = changes.firstOrNull { it.id.value == owner }
                    ?: changes.firstOrNull { it.pressed && !it.previousPressed }
                    ?: return@contacts
                if (!finger.pressed) {
                    if (!finger.isConsumed && tapStart != 0L && finger.uptimeMillis - tapStart <= 220L) {
                        lastTapMs = finger.uptimeMillis
                    }
                    release()
                    return@contacts
                }
                val radius = bounds.width / 2f
                val point = (finger.position - Offset(radius, radius)) / radius
                if (owner == null) {
                    owner = finger.id.value
                    origin = point
                    val now = finger.uptimeMillis
                    if (lastTapMs != 0L && now - lastTapMs <= 260L) {
                        tapStart = 0L
                        stickClicked = true
                        onClickChange(true)
                        view.performHapticFeedback(HapticFeedbackConstants.LONG_PRESS)
                    } else {
                        tapStart = now
                        view.performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP)
                    }
                    lastTapMs = 0L
                }
                val delta = point - origin
                val distance = delta.getDistance()
                if (distance > 0.18f) tapStart = 0L
                val magnitude = ((distance - 0.06f) / 0.56f).coerceIn(0f, 1f)
                axis = if (magnitude == 0f) Offset.Zero else delta * (magnitude / distance)
                onMove(axis.x, -axis.y)
            },
    ) {
        val r = this.size.minDimension * 0.48f
        val strokePx = 0.9.dp.toPx()

        drawCircle(recess, r)
        drawCircle(Color.Black, r * 0.93f)
        drawCircle(rim, r, style = Stroke(strokePx))

        val fraction = if (active) 1f else springBack
        val travel = origin * 0.4f + axis * 0.45f
        val cap = center + travel * (r * fraction * 0.36f / maxOf(0.36f, travel.getDistance()))
        val capR = r * 0.61f * if (active) 0.95f else 1f
        val bowl = capR * 0.73f
        drawCircle(Color.Black, capR + strokePx, cap)
        drawCircle(
            Brush.verticalGradient(
                if (active) listOf(Color.Black, Color(0xFF363636))
                else listOf(Color(0xFF63676D), Color(0xFF232529)),
                startY = cap.y - capR, endY = cap.y + capR,
            ),
            capR, cap,
        )
        drawCircle(
            Brush.verticalGradient(listOf(Color(0xFF101114), Color(0xFF414349)),
                startY = cap.y - bowl, endY = cap.y + bowl),
            bowl, cap,
        )
        if (active) {
            drawCircle(Color.Black.copy(alpha = if (stickClicked) 0.55f else 0.3f), bowl, cap)
            drawCircle(recess, capR, cap, style = Stroke(strokePx))
        }
        drawCircle(Color(0xFF141518), bowl, cap, style = Stroke(strokePx))
    }
}

@Composable
private fun UnifiedDPad(
    size: Dp,
    style: OverlayStyle,
    onMaskChange: (Int) -> Unit,
) {
    val view = LocalView.current
    var activeMask by remember { mutableIntStateOf(0) }
    fun update(mask: Int) {
        if (mask == activeMask) return
        activeMask = mask
        onMaskChange(mask)
        if (mask != 0) view.performHapticFeedback(HapticFeedbackConstants.CLOCK_TICK)
    }
    Canvas(
        Modifier
            .size(size)
            .alpha(style.alpha)
            .clip(CircleShape)
            .contacts(style.enabled, Unit, { update(0) }) { bounds, changes ->
                val point = changes.firstOrNull { it.pressed }?.position
                val radius = bounds.width / 2f
                val delta = point?.minus(Offset(radius, radius))
                if (delta == null || delta.getDistance() < radius * 0.17f) {
                    update(0)
                } else {
                    val (x, y) = delta
                    var mask = 0
                    if (abs(x) >= abs(y) * 0.414214f) {
                        mask = if (x > 0) GamePadButtons.RIGHT else GamePadButtons.LEFT
                    }
                    if (abs(y) >= abs(x) * 0.414214f) {
                        mask = mask or (if (y > 0) GamePadButtons.DOWN else GamePadButtons.UP)
                    }
                    update(mask)
                }
            },
    ) {
        val w = this.size.width
        val h = this.size.height
        val arm = min(w, h) * 0.34f
        val pad = min(w, h) * 0.05f
        val r = arm * 0.22f
        val vL = (w - arm) / 2f
        val vR = vL + arm
        val hT = (h - arm) / 2f
        val hB = hT + arm
        val top = pad
        val bot = h - pad
        val lft = pad
        val rgt = w - pad
        val strokePx = 0.9.dp.toPx()

        val cross = Path().apply {
            moveTo(vL + r, top)
            lineTo(vR - r, top)
            quadraticTo(vR, top, vR, top + r)
            lineTo(vR, hT)
            lineTo(rgt - r, hT)
            quadraticTo(rgt, hT, rgt, hT + r)
            lineTo(rgt, hB - r)
            quadraticTo(rgt, hB, rgt - r, hB)
            lineTo(vR, hB)
            lineTo(vR, bot - r)
            quadraticTo(vR, bot, vR - r, bot)
            lineTo(vL + r, bot)
            quadraticTo(vL, bot, vL, bot - r)
            lineTo(vL, hB)
            lineTo(lft + r, hB)
            quadraticTo(lft, hB, lft, hB - r)
            lineTo(lft, hT + r)
            quadraticTo(lft, hT, lft + r, hT)
            lineTo(vL, hT)
            lineTo(vL, top + r)
            quadraticTo(vL, top, vL + r, top)
            close()
        }
        drawPath(cross, Color.Black, style = Stroke(3.5.dp.toPx()))
        val down = activeMask != 0
        scale(if (down) 0.95f else 1f) {
            drawPath(cross, molded)
            if (down) {
                val dx = when {
                    activeMask and GamePadButtons.LEFT != 0 -> -1f
                    activeMask and GamePadButtons.RIGHT != 0 -> 1f
                    else -> 0f
                }
                val dy = when {
                    activeMask and GamePadButtons.UP != 0 -> -1f
                    activeMask and GamePadButtons.DOWN != 0 -> 1f
                    else -> 0f
                }
                val shadow = Brush.linearGradient(
                    listOf(Color.Transparent, Color.Black.copy(alpha = 0.75f)),
                    center, center + Offset(dx * w, dy * h) * 0.42f,
                )
                drawPath(cross, shadow)
            }
            drawPath(cross, if (down) recess else rim, style = Stroke(width = strokePx))

            // Classic Nintendo D-Pad subtle directional ticks, generously inset from outer edges
            val cx = w / 2f
            val cy = h / 2f
            val tickStart = min(w, h) * 0.23f
            val tickEnd = min(w, h) * 0.35f
            val tickW = 1.75.dp.toPx()
            fun tick(dirX: Float, dirY: Float, lit: Boolean) {
                drawLine(
                    color = if (lit) style.activeInk else style.idleInk,
                    start = Offset(cx + dirX * tickStart, cy + dirY * tickStart),
                    end = Offset(cx + dirX * tickEnd, cy + dirY * tickEnd),
                    strokeWidth = tickW,
                    cap = StrokeCap.Round,
                )
            }
            tick(0f, -1f, (activeMask and GamePadButtons.UP) != 0)
            tick(0f, 1f, (activeMask and GamePadButtons.DOWN) != 0)
            tick(-1f, 0f, (activeMask and GamePadButtons.LEFT) != 0)
            tick(1f, 0f, (activeMask and GamePadButtons.RIGHT) != 0)
            val pivot = arm * 0.17f
            drawCircle(Brush.verticalGradient(listOf(Color.Black, Color(0xFF484B50)), startY = cy - pivot, endY = cy + pivot), pivot)
            drawCircle(Color.Black, pivot, style = Stroke(strokePx))
        }
    }
}

private const val FACE_OFFSET = 0.315f
private const val FACE_HIT = 0.25f

private val FaceZone = GenericShape { size, _ ->
    val center = Offset(size.width / 2f, size.height / 2f)
    val shift = size.width * FACE_OFFSET
    val radius = size.width * FACE_HIT
    addOval(Rect(center + Offset(shift, 0f), radius))
    addOval(Rect(center - Offset(shift, 0f), radius))
    addOval(Rect(center + Offset(0f, shift), radius))
    addOval(Rect(center - Offset(0f, shift), radius))
}

@Composable
private fun AbxyDiamondPad(
    size: Dp,
    style: OverlayStyle,
    onMaskChange: (Int) -> Unit,
) {
    val view = LocalView.current
    var activeMask by remember { mutableIntStateOf(0) }
    val btnDiameter = size * (1f - 2f * FACE_OFFSET)
    fun update(mask: Int) {
        if (mask == activeMask) return
        val added = mask and activeMask.inv()
        activeMask = mask
        onMaskChange(mask)
        if (added != 0) view.performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP)
    }
    Box(
        Modifier
            .size(size)
            .alpha(style.alpha)
            .clip(FaceZone)
            .contacts(style.enabled, Unit, { update(0) }) { bounds, changes ->
                var mask = 0
                for (change in changes) {
                    if (!change.pressed) continue
                    val (x, y) = change.position / bounds.width.toFloat() - Offset(0.5f, 0.5f)
                    val dx = abs(x) - FACE_OFFSET
                    val dy = abs(y) - FACE_OFFSET
                    if (dx * dx + y * y <= FACE_HIT * FACE_HIT) {
                        mask = mask or (if (x > 0) GamePadButtons.A else GamePadButtons.Y)
                    }
                    if (dy * dy + x * x <= FACE_HIT * FACE_HIT) {
                        mask = mask or (if (y > 0) GamePadButtons.B else GamePadButtons.X)
                    }
                }
                update(mask)
            },
    ) {
        FaceCap("X", (activeMask and GamePadButtons.X) != 0, btnDiameter, style, Modifier.align(Alignment.TopCenter))
        FaceCap("Y", (activeMask and GamePadButtons.Y) != 0, btnDiameter, style, Modifier.align(Alignment.CenterStart))
        FaceCap("A", (activeMask and GamePadButtons.A) != 0, btnDiameter, style, Modifier.align(Alignment.CenterEnd))
        FaceCap("B", (activeMask and GamePadButtons.B) != 0, btnDiameter, style, Modifier.align(Alignment.BottomCenter))
    }
}

@Composable
private fun FaceCap(
    label: String,
    pressed: Boolean,
    diameter: Dp,
    style: OverlayStyle,
    modifier: Modifier = Modifier,
) {
    Box(
        modifier = modifier
            .size(diameter)
            .cap(CircleShape, pressed, gloss),
        contentAlignment = Alignment.Center,
    ) {
        Text(
            label,
            color = if (pressed) style.activeInk else style.idleInk,
            fontSize = with(LocalDensity.current) { (diameter * 0.44f).toSp() },
            fontWeight = FontWeight.Bold,
        )
    }
}
