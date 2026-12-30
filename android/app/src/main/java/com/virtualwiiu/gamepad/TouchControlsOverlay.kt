package com.virtualwiiu.gamepad

import android.view.HapticFeedbackConstants
import androidx.compose.animation.core.animateFloatAsState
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
private val homeBlue = Color(0xFF55C9F2)
private val pressedFace = Brush.verticalGradient(listOf(Color(0xFF9BCADA), Color(0xFFE2F7FF)))

private class OverlayStyle(opacity: Float, val enabled: Boolean) {
    // Fade each finished control as a unit so its layers retain their contrast.
    val alpha = sqrt(opacity.coerceIn(0.15f, 1f))
    val idleInk = Color(0xFFF5F6FA)
    val activeFill = Color(0xFFBCE9F8)
    val activeInk = Color(0xFF101318)
}

private fun Modifier.cap(shape: RoundedCornerShape, pressed: Boolean, face: Brush = molded) =
    scale(if (pressed) 0.95f else 1f)
        .background(Color.Black, shape)
        .padding(1.15.dp)
        .background(if (pressed) pressedFace else face, shape)
        .border(0.85.dp, rim, shape)

// Extend the surround into the reserved gutter. Never clip the SurfaceView or its input layer.
private fun Modifier.bezel(gutter: Dp) = drawBehind {
    val edge = gutter.toPx()
    val outer = Offset(-edge, -edge)
    val frame = Size(size.width + edge * 2, size.height + edge * 2)
    val radius = CornerRadius(edge * 2)
    drawRoundRect(Color(0xFF050608), outer, frame, radius)
    drawRoundRect(recess, outer, frame, radius, style = Stroke(0.9.dp.toPx()))
    drawRect(Color.Black)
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
    screenContent: @Composable (Modifier) -> Unit,
) {
    val style = remember(opacity, acceptTouch) { OverlayStyle(opacity, acceptTouch) }
    val density = LocalDensity.current
    val cutout = WindowInsets.displayCutout
    // Static hardware cutout clearance only — never reacts to transient status/nav bars or modal sheets,
    // so controls and video never rescale or tween when opening the Controls sheet or swiping system bars.
    val leftPad = with(density) { maxOf(cutout.getLeft(this, LayoutDirection.Ltr).toDp() + 6.dp, 14.dp) }
    val rightPad = with(density) { maxOf(cutout.getRight(this, LayoutDirection.Ltr).toDp() + 6.dp, 14.dp) }
    val topPad = with(density) { maxOf(cutout.getTop(this).toDp() + 6.dp, 10.dp) }
    val bottomPad = with(density) { maxOf(cutout.getBottom(this).toDp() + 6.dp, 10.dp) }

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
            val u = minOf(maxHeight / 340f, maxWidth / 640f, 1.25.dp)
            val colW = u * 106f
            val triggerW = u * 62f
            val triggerH = u * 26f
            val stickSize = u * 82f
            val dpadSize = u * 100f
            val abxySize = u * 102f
            val bezelBtn = u * 28f
            val homeSize = u * 30f
            val gutter = u * 6f
            val aspect = 854f / 480f
            val screenWidth = minOf(
                maxWidth - (colW + gutter) * 2f,
                (maxHeight - homeSize - gutter * 2f) * aspect,
            )
            val groupGap = u * 10f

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
                        verticalArrangement = Arrangement.spacedBy(u * 5f),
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

                // ---- CENTER: 100% Unobstructed 854x480 Screen + Authentic Wii U Bottom Bezel ----
                Column(
                    modifier = Modifier
                        .weight(1f)
                        .fillMaxHeight(),
                    horizontalAlignment = Alignment.CenterHorizontally,
                    verticalArrangement = Arrangement.Center,
                ) {
                    Box(
                        Modifier
                            .width(screenWidth)
                            .aspectRatio(aspect)
                            .bezel(gutter),
                    ) {
                        screenContent(Modifier.fillMaxSize())
                    }

                    Spacer(Modifier.height(gutter * 2f))

                    // Authentic Wii U GamePad bottom bezel:
                    // Left: Controls (circle) · Center: HOME (circle) · Right: TV (rounded square) + Power (circle)
                    Box(
                        modifier = Modifier
                            .width(screenWidth)
                            .height(homeSize),
                    ) {
                        OverlayButton(
                            label = "Controls",
                            width = bezelBtn,
                            height = bezelBtn,
                            shape = CircleShape,
                            style = style,
                            modifier = Modifier.align(Alignment.CenterStart),
                            onClick = onOpenMenu,
                        )

                        OverlayButton(
                            label = "HOME",
                            width = homeSize,
                            height = homeSize,
                            shape = CircleShape,
                            style = style,
                            modifier = Modifier.align(Alignment.Center),
                            onChange = { inputState.setTouchButton(GamePadButtons.HOME, it) },
                        )

                        Row(
                            modifier = Modifier.align(Alignment.CenterEnd),
                            horizontalArrangement = Arrangement.spacedBy(u * 8f),
                            verticalAlignment = Alignment.CenterVertically,
                        ) {
                            OverlayButton(
                                label = "TV",
                                width = u * 30f,
                                height = u * 24f,
                                shape = RoundedCornerShape(5.dp),
                                style = style,
                                onClick = onPressTv,
                            )
                            OverlayButton(
                                label = "Power",
                                width = bezelBtn,
                                height = bezelBtn,
                                shape = CircleShape,
                                style = style,
                                onClick = onPressPower,
                            )
                        }
                    }
                }

                // ---- RIGHT COLUMN: Compact upper-aligned R/ZR -> Right Stick -> ABXY -> + / - ----
                Column(
                    modifier = Modifier
                        .width(colW)
                        .fillMaxHeight(),
                    horizontalAlignment = Alignment.CenterHorizontally,
                    verticalArrangement = Arrangement.Top,
                ) {
                    Column(
                        horizontalAlignment = Alignment.CenterHorizontally,
                        verticalArrangement = Arrangement.spacedBy(u * 5f),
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

                    Spacer(Modifier.height(u * 8f))

                    // Authentic Wii U GamePad placement: + and - tucked cleanly right below ABXY
                    Row(
                        horizontalArrangement = Arrangement.spacedBy(u * 10f),
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        OverlayButton(
                            label = "−",
                            width = u * 28f,
                            height = u * 28f,
                            shape = CircleShape,
                            style = style,
                            onChange = { inputState.setTouchButton(GamePadButtons.MINUS, it) },
                        )
                        OverlayButton(
                            label = "+",
                            width = u * 28f,
                            height = u * 28f,
                            shape = CircleShape,
                            style = style,
                            onChange = { inputState.setTouchButton(GamePadButtons.PLUS, it) },
                        )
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
private fun OverlayButton(
    label: String,
    width: Dp,
    height: Dp,
    shape: RoundedCornerShape,
    style: OverlayStyle,
    modifier: Modifier = Modifier,
    onClick: (() -> Unit)? = null,
    onChange: (Boolean) -> Unit = {},
) {
    val view = LocalView.current
    var pressed by remember { mutableStateOf(false) }
    fun update(down: Boolean) {
        if (pressed == down) return
        pressed = down
        onChange(down)
        if (down) view.performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP)
    }
    Box(
        modifier
            .size(width, height)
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
            .then(
                if (label == "HOME") Modifier.border(1.25.dp, homeBlue, CircleShape)
                else Modifier,
            )
            .cap(shape, pressed),
        contentAlignment = Alignment.Center,
    ) {
        val ink = if (pressed) style.activeInk else style.idleInk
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
                modifier = Modifier.size(height * 0.60f),
            )
        } else {
            val font = height * (if (label == "+" || label == "−") 0.62f else 0.44f)
            Text(
                label,
                color = ink,
                fontWeight = FontWeight.SemiBold,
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
        if (active) drawCircle(homeBlue, r * 0.94f, style = Stroke(strokePx))

        val fraction = if (active) 1f else springBack
        val travel = origin * 0.4f + axis * 0.45f
        val cap = center + travel * (r * fraction * 0.36f / maxOf(0.36f, travel.getDistance()))
        val capR = r * 0.61f
        val bowl = capR * 0.73f
        drawCircle(Color.Black, capR + strokePx, cap)
        drawCircle(
            Brush.verticalGradient(listOf(Color(0xFF63676D), Color(0xFF232529)),
                startY = cap.y - capR, endY = cap.y + capR),
            capR, cap,
        )
        drawCircle(
            Brush.verticalGradient(listOf(Color(0xFF101114), Color(0xFF414349)),
                startY = cap.y - bowl, endY = cap.y + bowl),
            bowl, cap,
        )
        drawCircle(if (stickClicked) homeBlue else Color(0xFF141518), bowl, cap, style = Stroke(strokePx))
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
        drawPath(cross, molded)
        drawPath(cross, rim, style = Stroke(width = strokePx))

        val corner = CornerRadius(r, r)
        val armLen = hT - top
        fun drawArmHighlight(tl: Offset, sz: Size) {
            drawRoundRect(color = style.activeFill, topLeft = tl, size = sz, cornerRadius = corner)
        }
        if ((activeMask and GamePadButtons.UP) != 0) drawArmHighlight(Offset(vL, top), Size(arm, armLen))
        if ((activeMask and GamePadButtons.DOWN) != 0) drawArmHighlight(Offset(vL, hB), Size(arm, bot - hB))
        if ((activeMask and GamePadButtons.LEFT) != 0) drawArmHighlight(Offset(lft, hT), Size(vL - lft, arm))
        if ((activeMask and GamePadButtons.RIGHT) != 0) drawArmHighlight(Offset(vR, hT), Size(rgt - vR, arm))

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
