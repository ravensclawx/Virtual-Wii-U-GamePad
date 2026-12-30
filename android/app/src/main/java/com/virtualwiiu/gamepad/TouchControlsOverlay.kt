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
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Rect
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.drawscope.clipPath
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

private const val DPAD_MASK =
    GamePadButtons.UP or GamePadButtons.DOWN or GamePadButtons.LEFT or GamePadButtons.RIGHT
private const val ABXY_MASK =
    GamePadButtons.A or GamePadButtons.B or GamePadButtons.X or GamePadButtons.Y

private val homeBlueLit = Color(0xFF22C3FF)
private val tvCyan = Color(0xFF5EC6FF)
private val powerRed = Color(0xFFF23E35)
private val outlineWidth = 1.2.dp

private fun controlFill(pressed: Boolean) = Color.White.copy(alpha = if (pressed) 0.21f else 0.06f)
private fun controlOutline(pressed: Boolean) = Color.White.copy(alpha = if (pressed) 0.82f else 0.36f)

private class OverlayStyle(val enabled: Boolean) {
    val alpha = 1f
}

private fun Modifier.cap(shape: RoundedCornerShape, pressed: Boolean, homeLed: Float = 0f) =
    scale(if (pressed) 0.95f else 1f)
        .background(controlFill(pressed), shape)
        .border(
            if (homeLed > 0f) 2.dp else outlineWidth,
            if (homeLed > 0f) homeBlueLit.copy(alpha = homeLed) else controlOutline(pressed),
            shape,
        )

@Composable
private fun BottomCell(
    unit: Dp,
    alpha: Float,
    label: String = "",
    width: Dp = unit * 42f,
    content: @Composable () -> Unit,
) {
    Column(Modifier.width(width), horizontalAlignment = Alignment.CenterHorizontally) {
        Box(Modifier.height(unit * 30f), contentAlignment = Alignment.Center) { content() }
        if (label.isNotEmpty()) {
            Spacer(Modifier.height(unit * 4.5f))
            SilkscreenLabel(label, unit, alpha)
        }
    }
}

/**
 * Full-screen layout container for the GamePad screen and optional on-screen controls:
 * - When [showControls] is false: largest uncropped 854x480 screen with a single quiet top-right Controls button.
 * - When [showControls] is true: shrinks the 854x480 screen just enough so EVERY pixel of the
 *   Wii U touchscreen (all 4 corners, top bar, and bottom dock) is 100% unobstructed and tappable,
 *   while keeping the left/right control columns compact so the screen stays as large as possible.
 */
@Composable
fun GamePadViewport(
    inputState: GamePadInputState,
    showControls: Boolean,
    onOpenMenu: () -> Unit,
    onPressSync: () -> Unit,
    onPressTv: () -> Unit,
    modifier: Modifier = Modifier,
    acceptTouch: Boolean = true,
    homeLed: Float = 0f,
    batteryLed: Int = 0,
    screenContent: @Composable (Modifier) -> Unit,
) {
    val style = remember(acceptTouch) { OverlayStyle(acceptTouch) }
    val aspect = 854f / 480f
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
                // Use full height on wide phones and fit the width on narrower tablets.
                screenContent(Modifier.aspectRatio(aspect, matchHeightConstraintsFirst = true))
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
                .background(Color.Black)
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
            val bottomButton = u * 24f
            val homeSize = u * 29f
            val bottomRowHeight = u * 45f
            val bottomGap = u * 8f
            // Leave two units for independent pixel rounding of the three stacked children.
            // The rollable face-button hit circles extend slightly beyond the visible diamond.
            val screenWidth = minOf(
                maxWidth - (colW + u * 3f) * 2f,
                (maxHeight - bottomGap - bottomRowHeight - u * 2f) * aspect,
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
                }

                // Keep the video and bottom row centered between equally wide control columns.
                Column(
                    modifier = Modifier
                        .weight(1f)
                        .fillMaxHeight(),
                    horizontalAlignment = Alignment.CenterHorizontally,
                    verticalArrangement = Arrangement.Center,
                ) {
                    Box(Modifier.width(screenWidth).aspectRatio(aspect)) {
                        screenContent(Modifier.fillMaxSize())
                    }

                    Spacer(Modifier.height(bottomGap))
                    Box(Modifier.width(screenWidth).height(bottomRowHeight)) {
                        Row(Modifier.align(Alignment.TopStart)) {
                            BottomCell(u, style.alpha) {
                                OverlayButton("Controls", bottomButton, bottomButton, CircleShape, style, onClick = onOpenMenu)
                            }
                            BottomCell(u, style.alpha, "SYNC", width = u * 28f) {
                                SyncDotButton(size = u * 9.5f, hitSize = u * 28f, style = style, onClick = onPressSync)
                            }
                        }
                        Box(Modifier.align(Alignment.TopCenter)) {
                            BottomCell(u, style.alpha, "HOME") {
                                OverlayButton(
                                    "HOME", homeSize, homeSize, CircleShape, style, homeLed = homeLed,
                                    onChange = { inputState.setTouchButton(GamePadButtons.HOME, it) },
                                )
                            }
                        }
                        Row(Modifier.align(Alignment.TopEnd)) {
                            BottomCell(u, style.alpha, "BATTERY") {
                                BatteryLedIndicator(batteryLed, u, style.alpha)
                            }
                            BottomCell(u, style.alpha, "CONTROL") {
                                OverlayButton(
                                    "TV", bottomButton, bottomButton, RoundedCornerShape(5.dp), style,
                                    glyphTint = tvCyan, onClick = onPressTv,
                                )
                            }
                            BottomCell(u, style.alpha, "POWER") {
                                OverlayButton(
                                    "Power", bottomButton, bottomButton, CircleShape, style,
                                    glyphTint = powerRed,
                                    onChange = { inputState.setTouchPower(it) },
                                )
                            }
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

                    Spacer(Modifier.height(u * 17f))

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
        color = Color.White.copy(alpha = alpha),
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
    Canvas(Modifier.size(unit * 14f).alpha(alpha)) {
        drawCircle(
            color = if (mode in 1..5) ledColor.copy(alpha = blink) else controlOutline(false),
            radius = size.minDimension * 0.23f,
        )
    }
}

@Composable
private fun SyncDotButton(
    size: Dp,
    hitSize: Dp,
    style: OverlayStyle,
    onClick: () -> Unit,
) {
    val view = LocalView.current
    var pressed by remember { mutableStateOf(false) }
    fun update(down: Boolean) {
        if (pressed == down) return
        pressed = down
        if (down) view.performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP)
    }
    Box(
        modifier = Modifier
            .size(hitSize)
            .alpha(style.alpha)
            .semantics(mergeDescendants = true) {
                role = Role.Button
                onClick {
                    onClick()
                    true
                }
            }
            .contacts(style.enabled, "Sync", { update(false) }) { bounds, changes ->
                val held = changes.any { it.pressed }
                if (pressed && !held && changes.any {
                        !it.isConsumed && it.previousPressed &&
                            it.position.x in 0f..bounds.width.toFloat() &&
                            it.position.y in 0f..bounds.height.toFloat()
                    }
                ) onClick()
                update(held)
            },
        contentAlignment = Alignment.Center,
    ) {
        Box(
            Modifier
                .size(size)
                .scale(if (pressed) 0.92f else 1f)
                .background(
                    powerRed.copy(alpha = if (pressed) 0.95f else 0.78f),
                    CircleShape,
                )
                .border(outlineWidth, powerRed.copy(alpha = if (pressed) 1f else 0.92f), CircleShape),
        )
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
            // Draw outside the alpha layer so the HOME bloom extends past the button bounds.
            .drawBehind {
                if (clampedHome > 0f) {
                    val radius = size.minDimension * 0.68f
                    drawCircle(
                        Brush.radialGradient(
                            0f to Color.Transparent,
                            0.68f to homeBlueLit.copy(alpha = 0.44f * clampedHome * style.alpha),
                            1f to Color.Transparent,
                            radius = radius,
                        ),
                        radius,
                    )
                }
            }
            .alpha(style.alpha)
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
            .cap(shape, pressed, clampedHome),
        contentAlignment = Alignment.Center,
    ) {
        val ink = glyphTint ?: Color.White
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
        val outline = Stroke(outlineWidth.toPx())
        drawCircle(controlOutline(active), r, style = outline)

        val fraction = if (active) 1f else springBack
        val travel = origin * 0.4f + axis * 0.45f
        val cap = center + travel * (r * fraction * 0.36f / maxOf(0.36f, travel.getDistance()))
        val capR = r * 0.61f * if (active) 0.95f else 1f
        drawCircle(controlFill(active), capR, cap)
        drawCircle(controlOutline(active), capR, cap, style = outline)
        if (stickClicked) {
            drawCircle(Color.White, capR * 0.72f, cap, style = outline)
        }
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
        val strokePx = outlineWidth.toPx()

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
        val down = activeMask != 0
        scale(if (down) 0.95f else 1f) {
            drawPath(cross, controlFill(false))
            drawPath(cross, controlOutline(down), style = Stroke(strokePx))

            val cx = w / 2f
            val cy = h / 2f
            val tickStart = min(w, h) * 0.23f
            val tickEnd = min(w, h) * 0.35f
            val tickW = 1.75.dp.toPx()
            fun tick(dirX: Float, dirY: Float, lit: Boolean) {
                if (lit) {
                    clipPath(cross) {
                        drawCircle(
                            Color.White.copy(alpha = 0.17f),
                            arm * 0.65f,
                            center + Offset(dirX, dirY) * tickEnd,
                        )
                    }
                }
                drawLine(
                    color = Color.White,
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
        FaceCap("X", (activeMask and GamePadButtons.X) != 0, btnDiameter, Modifier.align(Alignment.TopCenter))
        FaceCap("Y", (activeMask and GamePadButtons.Y) != 0, btnDiameter, Modifier.align(Alignment.CenterStart))
        FaceCap("A", (activeMask and GamePadButtons.A) != 0, btnDiameter, Modifier.align(Alignment.CenterEnd))
        FaceCap("B", (activeMask and GamePadButtons.B) != 0, btnDiameter, Modifier.align(Alignment.BottomCenter))
    }
}

@Composable
private fun FaceCap(
    label: String,
    pressed: Boolean,
    diameter: Dp,
    modifier: Modifier = Modifier,
) {
    Box(
        modifier = modifier
            .size(diameter)
            .cap(CircleShape, pressed),
        contentAlignment = Alignment.Center,
    ) {
        Text(
            label,
            color = Color.White,
            fontSize = with(LocalDensity.current) { (diameter * 0.44f).toSp() },
            fontWeight = FontWeight.Bold,
        )
    }
}
