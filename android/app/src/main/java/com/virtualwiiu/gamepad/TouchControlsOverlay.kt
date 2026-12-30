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
import androidx.compose.foundation.layout.WindowInsets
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
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.scale
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Rect
import androidx.compose.ui.geometry.Size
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

private const val DPAD_MASK =
    GamePadButtons.UP or GamePadButtons.DOWN or GamePadButtons.LEFT or GamePadButtons.RIGHT
private const val ABXY_MASK =
    GamePadButtons.A or GamePadButtons.B or GamePadButtons.X or GamePadButtons.Y

/**
 * Cohesive Cemu/Dolphin-style translucent color palette derived from a single user opacity [0.15..1.0].
 * - Idle: subtle translucent dark fill + crisp uniform white stroke & glyph (readable on both bright
 *   white Wii U menus and dark scenes, while remaining genuinely see-through).
 * - Pressed: crisp inverted translucent white fill + dark glyph (instant, unmistakable feedback).
 */
private data class OverlayStyle(val alpha: Float) {
    val idleFill: Color get() = Color.Black.copy(alpha = (alpha * 0.42f).coerceIn(0.06f, 0.55f))
    val idleStroke: Color get() = Color.White.copy(alpha = (alpha * 1.15f).coerceIn(0.18f, 0.90f))
    val idleInk: Color get() = Color.White.copy(alpha = (alpha * 1.45f).coerceIn(0.28f, 0.95f))

    val trackFill: Color get() = Color(0xFF808080).copy(alpha = (alpha * 0.24f).coerceIn(0.04f, 0.30f))
    val trackStroke: Color get() = Color.White.copy(alpha = (alpha * 0.85f).coerceIn(0.14f, 0.72f))

    val activeFill: Color get() = Color.White.copy(alpha = (alpha * 1.45f).coerceIn(0.35f, 0.85f))
    val activeStroke: Color get() = Color.White.copy(alpha = (alpha * 1.75f).coerceIn(0.55f, 0.98f))
    val activeInk: Color get() = Color(0xFF101318)
}

@Composable
fun GamePadTouchOverlay(
    inputState: GamePadInputState,
    showControls: Boolean,
    onOpenMenu: () -> Unit,
    onPressTv: () -> Unit,
    onPressPower: () -> Unit,
    modifier: Modifier = Modifier,
    opacity: Float = 0.42f,
) {
    val style = remember(opacity) { OverlayStyle(opacity.coerceIn(0.15f, 1.0f)) }
    val density = LocalDensity.current
    val cutout = WindowInsets.displayCutout
    // Static hardware cutout clearance only — never reacts to transient status/nav bars or modal sheets,
    // so controls never rescale or jump when opening the Controls sheet or swiping system bars.
    val leftPad = with(density) { maxOf(cutout.getLeft(this, LayoutDirection.Ltr).toDp() + 8.dp, 16.dp) }
    val rightPad = with(density) { maxOf(cutout.getRight(this, LayoutDirection.Ltr).toDp() + 8.dp, 16.dp) }
    val topPad = with(density) { maxOf(cutout.getTop(this).toDp() + 8.dp, 12.dp) }
    val bottomPad = with(density) { maxOf(cutout.getBottom(this).toDp() + 8.dp, 14.dp) }

    CompositionLocalProvider(LocalLayoutDirection provides LayoutDirection.Ltr) {
        BoxWithConstraints(
            modifier
                .fillMaxSize()
                .padding(start = leftPad, end = rightPad, top = topPad, bottom = bottomPad),
        ) {
            if (!showControls) {
                OverlayButton(
                    label = "Controls",
                    width = 40.dp,
                    height = 32.dp,
                    shape = RoundedCornerShape(50),
                    style = style,
                    modifier = Modifier.align(Alignment.TopEnd),
                    onClick = onOpenMenu,
                )
                return@BoxWithConstraints
            }

            // Proportional unit capped cleanly for phones and tablets (inspired by Cemu Android)
            val u = minOf(maxHeight / 336f, maxWidth / 640f, 1.25.dp)
            val triggerW = u * 64f
            val triggerH = u * 29f
            val stickSize = u * 86f
            val dpadSize = u * 108f
            val abxySize = u * 112f
            val smallW = u * 38f
            val smallH = u * 26f
            val gap = u * 6f

            // ---- BOTTOM-CENTER AUTHENTIC WII U BEZEL BAR (Controls · HOME · TV · Power) ----
            Row(
                modifier = Modifier.align(Alignment.BottomCenter),
                horizontalArrangement = Arrangement.spacedBy(gap),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                OverlayButton(
                    label = "Controls",
                    width = smallW,
                    height = smallH,
                    shape = RoundedCornerShape(50),
                    style = style,
                    onClick = onOpenMenu,
                )
                OverlayButton(
                    label = "HOME",
                    width = u * 48f,
                    height = smallH,
                    shape = RoundedCornerShape(50),
                    style = style,
                    onChange = { inputState.setTouchButton(GamePadButtons.HOME, it) },
                )
                OverlayButton(
                    label = "TV",
                    width = smallW,
                    height = smallH,
                    shape = RoundedCornerShape(50),
                    style = style,
                    onClick = onPressTv,
                )
                OverlayButton(
                    label = "Power",
                    width = smallW,
                    height = smallH,
                    shape = RoundedCornerShape(50),
                    style = style,
                    onClick = onPressPower,
                )
            }

            // ---- LEFT SIDE (L/ZL stacked -> Left Stick [double-tap=L3] -> Cross D-Pad + Minus) ----
            Column(
                modifier = Modifier
                    .align(Alignment.CenterStart)
                    .fillMaxHeight(),
                horizontalAlignment = Alignment.Start,
                verticalArrangement = Arrangement.SpaceBetween,
            ) {
                // Stacked L above ZL (keeps narrow footprint inside outer pillarbox)
                Column(verticalArrangement = Arrangement.spacedBy(gap)) {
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

                AnalogStickPad(
                    size = stickSize,
                    style = style,
                    modifier = Modifier.padding(start = u * 6f),
                    onMove = { x, y -> inputState.setTouchLeftStick(x, y) },
                    onClickChange = inputState::setTouchL3,
                )

                Row(
                    verticalAlignment = Alignment.Bottom,
                    horizontalArrangement = Arrangement.spacedBy(gap),
                ) {
                    UnifiedDPad(
                        size = dpadSize,
                        style = style,
                        onMaskChange = { inputState.setTouchButtonGroup(DPAD_MASK, it) },
                    )
                    OverlayButton(
                        label = "−",
                        width = smallW,
                        height = smallH,
                        shape = RoundedCornerShape(50),
                        style = style,
                        modifier = Modifier.padding(bottom = u * 2f),
                        onChange = { inputState.setTouchButton(GamePadButtons.MINUS, it) },
                    )
                }
            }

            // ---- RIGHT SIDE (R/ZR stacked -> Right Stick [double-tap=R3] -> Plus + ABXY) ----
            Column(
                modifier = Modifier
                    .align(Alignment.CenterEnd)
                    .fillMaxHeight(),
                horizontalAlignment = Alignment.End,
                verticalArrangement = Arrangement.SpaceBetween,
            ) {
                // Stacked R above ZR (stays in right pillarbox, never covers Wii U swap-screen button)
                Column(verticalArrangement = Arrangement.spacedBy(gap)) {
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

                AnalogStickPad(
                    size = stickSize,
                    style = style,
                    modifier = Modifier.padding(end = u * 6f),
                    onMove = { x, y -> inputState.setTouchRightStick(x, y) },
                    onClickChange = inputState::setTouchR3,
                )

                Row(
                    verticalAlignment = Alignment.Bottom,
                    horizontalArrangement = Arrangement.spacedBy(gap),
                ) {
                    OverlayButton(
                        label = "+",
                        width = smallW,
                        height = smallH,
                        shape = RoundedCornerShape(50),
                        style = style,
                        modifier = Modifier.padding(bottom = u * 2f),
                        onChange = { inputState.setTouchButton(GamePadButtons.PLUS, it) },
                    )
                    AbxyDiamondPad(
                        size = abxySize,
                        style = style,
                        onMaskChange = { inputState.setTouchButtonGroup(ABXY_MASK, it) },
                    )
                }
            }
        }
    }
}

private fun Modifier.contacts(
    key: Any,
    onRelease: () -> Unit,
    onEvent: (IntSize, List<PointerInputChange>) -> Unit,
) = pointerInput(key) {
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
            .scale(if (pressed) 0.95f else 1f)
            .clip(shape)
            .semantics(mergeDescendants = true) {
                role = Role.Button
                if (onClick != null) onClick {
                    onClick.invoke()
                    true
                }
            }
            .contacts(label, { update(false) }) { bounds, changes ->
                val held = changes.any { it.pressed }
                if (pressed && !held && changes.any {
                        !it.isConsumed && it.previousPressed &&
                            it.position.x in 0f..bounds.width.toFloat() &&
                            it.position.y in 0f..bounds.height.toFloat()
                    }
                ) onClick?.invoke()
                update(held)
            }
            .background(if (pressed) style.activeFill else style.idleFill)
            .border(1.35.dp, if (pressed) style.activeStroke else style.idleStroke, shape),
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
    var lastTapMs by remember { mutableStateOf(0L) }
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
            .clip(CircleShape)
            .contacts(Unit, ::release) { bounds, changes ->
                val finger = changes.firstOrNull { it.id.value == owner }
                    ?: changes.firstOrNull { it.pressed && !it.previousPressed }
                    ?: return@contacts
                if (!finger.pressed) {
                    release()
                    return@contacts
                }
                val radius = bounds.width / 2f
                val point = (finger.position - Offset(radius, radius)) / radius
                if (owner == null) {
                    owner = finger.id.value
                    origin = point
                    val now = android.os.SystemClock.uptimeMillis()
                    if (now - lastTapMs <= 260L) {
                        stickClicked = true
                        onClickChange(true)
                        view.performHapticFeedback(HapticFeedbackConstants.LONG_PRESS)
                    } else {
                        view.performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP)
                    }
                    lastTapMs = now
                }
                val delta = point - origin
                val distance = delta.getDistance()
                val magnitude = ((distance - 0.06f) / 0.56f).coerceIn(0f, 1f)
                axis = if (magnitude == 0f) Offset.Zero else delta * (magnitude / distance)
                onMove(axis.x, -axis.y)
            },
    ) {
        val r = this.size.minDimension * 0.48f
        val strokePx = 1.35.dp.toPx()

        // Cemu-style neutral translucent outer track
        drawCircle(style.trackFill, r)
        drawCircle(if (active) style.activeStroke else style.trackStroke, r, style = Stroke(strokePx))

        val fraction = if (active) 1f else springBack
        val travel = origin * 0.45f + axis * 0.50f
        val cap = center + travel * (r * fraction * 0.50f / maxOf(0.50f, travel.getDistance()))
        val capR = r * 0.54f

        // Cemu-style matching thumbstick cap (inverts to bright white when active)
        drawCircle(if (active) style.activeFill else style.idleFill, capR, cap)
        drawCircle(if (active) style.activeStroke else style.idleStroke, capR, cap, style = Stroke(strokePx))
        // Subtle inner thumb dish ring
        drawCircle(
            if (active) style.activeInk.copy(alpha = 0.25f) else style.trackStroke,
            capR * 0.62f,
            cap,
            style = Stroke(1.dp.toPx()),
        )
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
            .clip(CircleShape)
            .contacts(Unit, { update(0) }) { bounds, changes ->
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
        val strokePx = 1.35.dp.toPx()

        // Single continuous 12-edge Nintendo cross path (zero double-blended seams)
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
        drawPath(cross, color = style.idleFill)
        drawPath(cross, color = style.idleStroke, style = Stroke(width = strokePx))

        // Active arm highlight (crisp Cemu white inversion)
        val corner = CornerRadius(r, r)
        val armLen = hT - top
        fun drawArmHighlight(tl: Offset, sz: Size) {
            drawRoundRect(color = style.activeFill, topLeft = tl, size = sz, cornerRadius = corner)
        }
        if ((activeMask and GamePadButtons.UP) != 0) drawArmHighlight(Offset(vL, top), Size(arm, armLen))
        if ((activeMask and GamePadButtons.DOWN) != 0) drawArmHighlight(Offset(vL, hB), Size(arm, bot - hB))
        if ((activeMask and GamePadButtons.LEFT) != 0) drawArmHighlight(Offset(lft, hT), Size(vL - lft, arm))
        if ((activeMask and GamePadButtons.RIGHT) != 0) drawArmHighlight(Offset(vR, hT), Size(rgt - vR, arm))

        // Classic Nintendo D-Pad subtle embossed directional ticks, generously inset from outer edges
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
        drawCircle(style.trackStroke, radius = arm * 0.17f, center = Offset(cx, cy), style = Stroke(1.dp.toPx()))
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
            .clip(FaceZone)
            .contacts(Unit, { update(0) }) { bounds, changes ->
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
            .scale(if (pressed) 0.94f else 1f)
            .clip(CircleShape)
            .background(if (pressed) style.activeFill else style.idleFill)
            .border(
                width = 1.35.dp,
                color = if (pressed) style.activeStroke else style.idleStroke,
                shape = CircleShape,
            ),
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
