package com.virtualwiiu.gamepad

import android.view.HapticFeedbackConstants
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.waitForUpOrCancellation
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.windowInsetsPadding
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.Home
import androidx.compose.material.icons.rounded.Tune
import androidx.compose.material3.Icon
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.input.pointer.PointerEventPass
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalView
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlin.math.PI
import kotlin.math.atan2
import kotlin.math.hypot
import kotlin.math.min

// Frosted translucent overlay palette: readable on both bright game scenes and black standby screens
private val GlassWell = Color(0x38000000)       // ~22% dark tint
private val GlassCap = Color(0x5212151C)        // ~32% dark frosted cap
private val GlassBorder = Color(0x48FFFFFF)     // ~28% crisp hairline rim
private val GlassLabel = Color(0xCCFFFFFF)      // ~80% white label
private val GlassLabelMuted = Color(0xA6FFFFFF) // ~65% secondary label
private val AccentCyan = Color(0xE600B4F0)
private val AccentCyanFill = Color(0x73009AC7)

private const val DPAD_MASK =
    GamePadButtons.UP or GamePadButtons.DOWN or GamePadButtons.LEFT or GamePadButtons.RIGHT
private const val ABXY_MASK =
    GamePadButtons.A or GamePadButtons.B or GamePadButtons.X or GamePadButtons.Y

/**
 * Translucent Wii U GamePad on-screen controls floating cleanly over the full-height video.
 * Respects Android WindowInsets.safeDrawing + generous rounded-corner margins on all devices,
 * and leaves the entire center touchscreen completely open for direct touch pass-through.
 *
 * Authentic Wii U GamePad layout:
 * - Left:  ZL / L shoulders -> Left Analog Stick (upper) -> Seamless Cross D-Pad (lower) + L3
 * - Right: R / ZR shoulders -> Right Analog Stick (upper) -> Rollable ABXY Diamond (lower) + - / + / R3
 * - Bottom center: quiet Menu, HOME, and TV bezel buttons
 */
@Composable
fun GamePadTouchOverlay(
    inputState: GamePadInputState,
    onOpenMenu: () -> Unit,
    onPressTv: () -> Unit,
    modifier: Modifier = Modifier,
) {
    BoxWithConstraints(
        modifier = modifier
            .fillMaxSize()
            .windowInsetsPadding(WindowInsets.safeDrawing)
            // Extra margin beyond system cutouts to stay comfortably clear of curved OLED corners
            // and gesture navigation edges on any Android phone or tablet.
            .padding(horizontal = 24.dp, vertical = 16.dp),
    ) {
        val h = maxHeight
        val stickSize = (h.value * 0.30f).coerceIn(82f, 108f).dp
        val padSize = (h.value * 0.32f).coerceIn(90f, 116f).dp
        val shoulderWidth = (stickSize.value * 0.56f).coerceIn(48f, 62f).dp

        // ---- LEFT CLUSTER: ZL / L -> Left Analog Stick -> Cross D-Pad + L3 ----
        Column(
            modifier = Modifier
                .align(Alignment.CenterStart)
                .fillMaxHeight(),
            horizontalAlignment = Alignment.CenterHorizontally,
            verticalArrangement = Arrangement.SpaceBetween,
        ) {
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                ShoulderTrigger(
                    label = "ZL",
                    width = shoulderWidth,
                    onChange = { inputState.setTouchButton(GamePadButtons.ZL, it) },
                )
                ShoulderTrigger(
                    label = "L",
                    width = shoulderWidth,
                    onChange = { inputState.setTouchButton(GamePadButtons.L, it) },
                )
            }

            AnalogStickPad(
                size = stickSize,
                onMove = { x, y -> inputState.setTouchLeftStick(x, y) },
            )

            UnifiedDPad(
                size = padSize,
                onMaskChange = { mask -> inputState.setTouchButtonGroup(DPAD_MASK, mask) },
            )

            SmallPillButton(
                label = "L3",
                width = 46.dp,
                onChange = { inputState.setTouchL3(it) },
            )
        }

        // ---- RIGHT CLUSTER: R / ZR -> Right Analog Stick -> ABXY Diamond + - / + / R3 ----
        Column(
            modifier = Modifier
                .align(Alignment.CenterEnd)
                .fillMaxHeight(),
            horizontalAlignment = Alignment.CenterHorizontally,
            verticalArrangement = Arrangement.SpaceBetween,
        ) {
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                ShoulderTrigger(
                    label = "R",
                    width = shoulderWidth,
                    onChange = { inputState.setTouchButton(GamePadButtons.R, it) },
                )
                ShoulderTrigger(
                    label = "ZR",
                    width = shoulderWidth,
                    onChange = { inputState.setTouchButton(GamePadButtons.ZR, it) },
                )
            }

            AnalogStickPad(
                size = stickSize,
                onMove = { x, y -> inputState.setTouchRightStick(x, y) },
            )

            AbxyDiamondPad(
                size = padSize,
                onMaskChange = { mask -> inputState.setTouchButtonGroup(ABXY_MASK, mask) },
            )

            Row(
                horizontalArrangement = Arrangement.spacedBy(6.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                SmallPillButton(
                    label = "−",
                    width = 36.dp,
                    onChange = { inputState.setTouchButton(GamePadButtons.MINUS, it) },
                )
                SmallPillButton(
                    label = "+",
                    width = 36.dp,
                    onChange = { inputState.setTouchButton(GamePadButtons.PLUS, it) },
                )
                SmallPillButton(
                    label = "R3",
                    width = 40.dp,
                    onChange = { inputState.setTouchR3(it) },
                )
            }
        }

        // ---- BOTTOM CENTER: Authentic Wii U GamePad bezel controls (Menu · HOME · TV) ----
        Row(
            modifier = Modifier.align(Alignment.BottomCenter),
            horizontalArrangement = Arrangement.spacedBy(12.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            BezelActionButton(onClick = onOpenMenu) {
                Icon(
                    Icons.Rounded.Tune,
                    contentDescription = "Controls",
                    tint = GlassLabelMuted,
                    modifier = Modifier.size(17.dp),
                )
            }

            HomeBezelButton(
                onChange = { inputState.setTouchButton(GamePadButtons.HOME, it) },
            )

            BezelActionButton(onClick = onPressTv) {
                Text(
                    "TV",
                    color = GlassLabelMuted,
                    fontSize = 11.sp,
                    fontWeight = FontWeight.SemiBold,
                    letterSpacing = 0.6.sp,
                )
            }
        }
    }
}

@Composable
private fun ShoulderTrigger(
    label: String,
    width: Dp,
    onChange: (Boolean) -> Unit,
) {
    val view = LocalView.current
    var pressed by remember { mutableStateOf(false) }
    val shape = RoundedCornerShape(12.dp)
    Box(
        modifier = Modifier
            .width(width)
            .height(32.dp)
            .clip(shape)
            .background(if (pressed) AccentCyanFill else GlassCap)
            .border(1.dp, if (pressed) AccentCyan else GlassBorder, shape)
            .pointerInput(label) {
                awaitEachGesture {
                    awaitFirstDown(requireUnconsumed = false)
                    pressed = true
                    view.performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP)
                    onChange(true)
                    waitForUpOrCancellation()
                    pressed = false
                    onChange(false)
                }
            },
        contentAlignment = Alignment.Center,
    ) {
        Text(
            label,
            color = if (pressed) Color.White else GlassLabel,
            fontSize = 12.sp,
            fontWeight = FontWeight.SemiBold,
            letterSpacing = 0.5.sp,
        )
    }
}

@Composable
private fun SmallPillButton(
    label: String,
    width: Dp,
    onChange: (Boolean) -> Unit,
) {
    val view = LocalView.current
    var pressed by remember { mutableStateOf(false) }
    val shape = RoundedCornerShape(50)
    Box(
        modifier = Modifier
            .width(width)
            .height(28.dp)
            .clip(shape)
            .background(if (pressed) AccentCyanFill else GlassWell)
            .border(1.dp, if (pressed) AccentCyan else GlassBorder, shape)
            .pointerInput(label) {
                awaitEachGesture {
                    awaitFirstDown(requireUnconsumed = false)
                    pressed = true
                    view.performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP)
                    onChange(true)
                    waitForUpOrCancellation()
                    pressed = false
                    onChange(false)
                }
            },
        contentAlignment = Alignment.Center,
    ) {
        Text(
            label,
            color = if (pressed) Color.White else GlassLabelMuted,
            fontSize = if (label.length == 1) 15.sp else 11.sp,
            fontWeight = FontWeight.SemiBold,
        )
    }
}

@Composable
private fun HomeBezelButton(onChange: (Boolean) -> Unit) {
    val view = LocalView.current
    var pressed by remember { mutableStateOf(false) }
    val shape = RoundedCornerShape(50)
    Box(
        modifier = Modifier
            .width(52.dp)
            .height(28.dp)
            .clip(shape)
            .background(if (pressed) AccentCyanFill else GlassWell)
            .border(1.dp, if (pressed) AccentCyan else GlassBorder, shape)
            .pointerInput(Unit) {
                awaitEachGesture {
                    awaitFirstDown(requireUnconsumed = false)
                    pressed = true
                    view.performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP)
                    onChange(true)
                    waitForUpOrCancellation()
                    pressed = false
                    onChange(false)
                }
            },
        contentAlignment = Alignment.Center,
    ) {
        Icon(
            Icons.Rounded.Home,
            contentDescription = "HOME",
            tint = if (pressed) Color.White else GlassLabel,
            modifier = Modifier.size(17.dp),
        )
    }
}

@Composable
private fun BezelActionButton(
    onClick: () -> Unit,
    content: @Composable () -> Unit,
) {
    val view = LocalView.current
    var pressed by remember { mutableStateOf(false) }
    val shape = RoundedCornerShape(50)
    Box(
        modifier = Modifier
            .width(40.dp)
            .height(28.dp)
            .clip(shape)
            .background(if (pressed) AccentCyanFill else GlassWell)
            .border(1.dp, if (pressed) AccentCyan else GlassBorder, shape)
            .pointerInput(Unit) {
                awaitEachGesture {
                    awaitFirstDown(requireUnconsumed = false)
                    pressed = true
                    view.performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP)
                    val up = waitForUpOrCancellation()
                    pressed = false
                    if (up != null) onClick()
                }
            },
        contentAlignment = Alignment.Center,
    ) {
        content()
    }
}

/**
 * Translucent concave Wii U thumbstick with smooth 360-degree radial tracking.
 */
@Composable
private fun AnalogStickPad(
    size: Dp,
    onMove: (Float, Float) -> Unit,
) {
    val view = LocalView.current
    var active by remember { mutableStateOf(false) }
    var normX by remember { mutableStateOf(0f) }
    var normY by remember { mutableStateOf(0f) }

    Canvas(
        modifier = Modifier
            .size(size)
            .pointerInput(Unit) {
                awaitPointerEventScope {
                    var trackedId: Long? = null
                    while (true) {
                        val event = awaitPointerEvent(PointerEventPass.Main)
                        val cx = this.size.width / 2f
                        val cy = this.size.height / 2f
                        val maxR = min(cx, cy) * 0.62f

                        val tracked = trackedId?.let { id -> event.changes.firstOrNull { it.id.value == id } }
                        if (tracked == null) {
                            val down = event.changes.firstOrNull { it.pressed }
                            if (down != null) {
                                trackedId = down.id.value
                                active = true
                                view.performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP)
                                val dx = down.position.x - cx
                                val dy = down.position.y - cy
                                val dist = hypot(dx, dy)
                                val scale = if (dist > maxR && dist > 0f) maxR / dist else 1f
                                val nx = ((dx * scale) / maxR).coerceIn(-1f, 1f)
                                val ny = (-(dy * scale) / maxR).coerceIn(-1f, 1f)
                                normX = nx
                                normY = ny
                                onMove(nx, ny)
                                down.consume()
                            }
                        } else if (!tracked.pressed) {
                            trackedId = null
                            active = false
                            normX = 0f
                            normY = 0f
                            onMove(0f, 0f)
                            tracked.consume()
                        } else {
                            val dx = tracked.position.x - cx
                            val dy = tracked.position.y - cy
                            val dist = hypot(dx, dy)
                            val scale = if (dist > maxR && dist > 0f) maxR / dist else 1f
                            val nx = ((dx * scale) / maxR).coerceIn(-1f, 1f)
                            val ny = (-(dy * scale) / maxR).coerceIn(-1f, 1f)
                            normX = nx
                            normY = ny
                            onMove(nx, ny)
                            tracked.consume()
                        }
                    }
                }
            },
    ) {
        val cx = this.size.width / 2f
        val cy = this.size.height / 2f
        val outerR = min(cx, cy) - 2f
        val maxTravel = outerR * 0.48f
        val capR = outerR * 0.46f

        // Translucent outer stick ring
        drawCircle(color = GlassWell, radius = outerR, center = Offset(cx, cy))
        drawCircle(
            color = if (active) AccentCyan.copy(alpha = 0.7f) else GlassBorder,
            radius = outerR,
            center = Offset(cx, cy),
            style = Stroke(width = 1.4.dp.toPx()),
        )

        // Subtle cardinal dots
        val tickColor = Color(0x40FFFFFF)
        val tickR = outerR * 0.84f
        drawCircle(tickColor, radius = 1.6.dp.toPx(), center = Offset(cx, cy - tickR))
        drawCircle(tickColor, radius = 1.6.dp.toPx(), center = Offset(cx, cy + tickR))
        drawCircle(tickColor, radius = 1.6.dp.toPx(), center = Offset(cx - tickR, cy))
        drawCircle(tickColor, radius = 1.6.dp.toPx(), center = Offset(cx + tickR, cy))

        // Translucent thumbstick cap
        val capCenter = Offset(cx + normX * maxTravel, cy - normY * maxTravel)
        drawCircle(
            color = if (active) AccentCyanFill else GlassCap,
            radius = capR,
            center = capCenter,
        )
        drawCircle(
            color = if (active) AccentCyan else Color(0x66FFFFFF),
            radius = capR,
            center = capCenter,
            style = Stroke(width = 1.6.dp.toPx()),
        )
        // Subtle inner concave ring
        drawCircle(
            color = Color(0x30FFFFFF),
            radius = capR * 0.58f,
            center = capCenter,
            style = Stroke(width = 1.dp.toPx()),
        )
    }
}

/**
 * Seamless translucent Nintendo cross D-Pad with continuous 8-way thumb sliding and diagonals.
 */
@Composable
private fun UnifiedDPad(
    size: Dp,
    onMaskChange: (Int) -> Unit,
) {
    val view = LocalView.current
    var activeMask by remember { mutableIntStateOf(0) }

    Canvas(
        modifier = Modifier
            .size(size)
            .pointerInput(Unit) {
                awaitPointerEventScope {
                    var trackedId: Long? = null
                    while (true) {
                        val event = awaitPointerEvent(PointerEventPass.Main)
                        val cx = this.size.width / 2f
                        val cy = this.size.height / 2f
                        val deadR = min(cx, cy) * 0.16f

                        val tracked = trackedId?.let { id -> event.changes.firstOrNull { it.id.value == id } }
                        val pos = when {
                            tracked == null -> {
                                val down = event.changes.firstOrNull { it.pressed }
                                if (down != null) {
                                    trackedId = down.id.value
                                    down.consume()
                                    down.position
                                } else null
                            }
                            !tracked.pressed -> {
                                trackedId = null
                                tracked.consume()
                                null
                            }
                            else -> {
                                tracked.consume()
                                tracked.position
                            }
                        }

                        val newMask = if (pos == null) {
                            0
                        } else {
                            val dx = pos.x - cx
                            val dy = pos.y - cy
                            if (hypot(dx, dy) < deadR) {
                                0
                            } else {
                                val deg = ((atan2(dy.toDouble(), dx.toDouble()) * 180.0 / PI) + 360.0) % 360.0
                                when {
                                    deg >= 337.5 || deg < 22.5 -> GamePadButtons.RIGHT
                                    deg < 67.5 -> GamePadButtons.RIGHT or GamePadButtons.DOWN
                                    deg < 112.5 -> GamePadButtons.DOWN
                                    deg < 157.5 -> GamePadButtons.DOWN or GamePadButtons.LEFT
                                    deg < 202.5 -> GamePadButtons.LEFT
                                    deg < 247.5 -> GamePadButtons.LEFT or GamePadButtons.UP
                                    deg < 292.5 -> GamePadButtons.UP
                                    else -> GamePadButtons.UP or GamePadButtons.RIGHT
                                }
                            }
                        }

                        if (newMask != activeMask) {
                            if (newMask != 0) {
                                view.performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP)
                            }
                            activeMask = newMask
                            onMaskChange(newMask)
                        }
                    }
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

        // Single continuous 12-edge Nintendo cross path (so translucent fill never double-blends
        // in the center AND the border traces only the outer perimeter cleanly!)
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
        drawPath(cross, color = GlassCap)
        drawPath(cross, color = GlassBorder, style = Stroke(width = 1.2.dp.toPx()))

        // Active arm highlight
        val corner = CornerRadius(r, r)
        val armLen = hT - top
        fun drawArmHighlight(tl: Offset, sz: Size) {
            drawRoundRect(color = AccentCyanFill, topLeft = tl, size = sz, cornerRadius = corner)
            drawRoundRect(color = AccentCyan, topLeft = tl, size = sz, cornerRadius = corner, style = Stroke(1.4.dp.toPx()))
        }
        if ((activeMask and GamePadButtons.UP) != 0) drawArmHighlight(Offset(vL, top), Size(arm, armLen))
        if ((activeMask and GamePadButtons.DOWN) != 0) drawArmHighlight(Offset(vL, hB), Size(arm, bot - hB))
        if ((activeMask and GamePadButtons.LEFT) != 0) drawArmHighlight(Offset(lft, hT), Size(vL - lft, arm))
        if ((activeMask and GamePadButtons.RIGHT) != 0) drawArmHighlight(Offset(vR, hT), Size(rgt - vR, arm))

        // Embossed directional arrows & subtle pivot dimple
        val tri = arm * 0.21f
        val cx = w / 2f
        val cy = h / 2f
        fun arrow(center: Offset, dx: Float, dy: Float, lit: Boolean) {
            val p = Path().apply {
                moveTo(center.x + dx * tri, center.y + dy * tri)
                lineTo(center.x - dy * tri * 0.7f - dx * tri * 0.5f, center.y + dx * tri * 0.7f - dy * tri * 0.5f)
                lineTo(center.x + dy * tri * 0.7f - dx * tri * 0.5f, center.y - dx * tri * 0.7f - dy * tri * 0.5f)
                close()
            }
            drawPath(p, color = if (lit) Color.White else Color(0x88FFFFFF))
        }
        val arrowOff = min(w, h) * 0.34f
        arrow(Offset(cx, cy - arrowOff), 0f, -1f, (activeMask and GamePadButtons.UP) != 0)
        arrow(Offset(cx, cy + arrowOff), 0f, 1f, (activeMask and GamePadButtons.DOWN) != 0)
        arrow(Offset(cx - arrowOff, cy), -1f, 0f, (activeMask and GamePadButtons.LEFT) != 0)
        arrow(Offset(cx + arrowOff, cy), 1f, 0f, (activeMask and GamePadButtons.RIGHT) != 0)
        drawCircle(color = Color(0x28FFFFFF), radius = arm * 0.19f, center = Offset(cx, cy), style = Stroke(1.dp.toPx()))
    }
}

/**
 * Multi-touch rollable ABXY diamond matching the Nintendo Wii U layout (X top, Y left, A right, B bottom).
 */
@Composable
private fun AbxyDiamondPad(
    size: Dp,
    onMaskChange: (Int) -> Unit,
) {
    val view = LocalView.current
    var activeMask by remember { mutableIntStateOf(0) }
    val btnDiameter = (size.value * 0.34f).coerceIn(32f, 42f).dp

    Box(
        modifier = Modifier
            .size(size)
            .pointerInput(Unit) {
                awaitPointerEventScope {
                    val activePointers = mutableMapOf<Long, Offset>()
                    while (true) {
                        val event = awaitPointerEvent(PointerEventPass.Main)
                        for (c in event.changes) {
                            if (c.pressed) {
                                activePointers[c.id.value] = c.position
                                c.consume()
                            } else {
                                activePointers.remove(c.id.value)
                            }
                        }

                        val w = this.size.width.toFloat()
                        val h = this.size.height.toFloat()
                        val cx = w / 2f
                        val cy = h / 2f
                        val r = min(w, h) * 0.315f
                        val hitR = min(w, h) * 0.265f

                        val centers = listOf(
                            GamePadButtons.X to Offset(cx, cy - r),
                            GamePadButtons.Y to Offset(cx - r, cy),
                            GamePadButtons.A to Offset(cx + r, cy),
                            GamePadButtons.B to Offset(cx, cy + r),
                        )

                        var newMask = 0
                        for (pt in activePointers.values) {
                            var hitAny = false
                            for ((mask, c) in centers) {
                                if (hypot(pt.x - c.x, pt.y - c.y) <= hitR) {
                                    newMask = newMask or mask
                                    hitAny = true
                                }
                            }
                            if (!hitAny && hypot(pt.x - cx, pt.y - cy) <= min(w, h) * 0.52f) {
                                val nearest = centers.minByOrNull { hypot(pt.x - it.second.x, pt.y - it.second.y) }
                                if (nearest != null) newMask = newMask or nearest.first
                            }
                        }

                        if (newMask != activeMask) {
                            if ((newMask and activeMask.inv()) != 0) {
                                view.performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP)
                            }
                            activeMask = newMask
                            onMaskChange(newMask)
                        }
                    }
                }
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
            .clip(CircleShape)
            .background(if (pressed) AccentCyanFill else GlassCap)
            .border(
                width = if (pressed) 1.6.dp else 1.2.dp,
                color = if (pressed) AccentCyan else GlassBorder,
                shape = CircleShape,
            ),
        contentAlignment = Alignment.Center,
    ) {
        Text(
            label,
            color = if (pressed) Color.White else GlassLabel,
            fontSize = 15.sp,
            fontWeight = FontWeight.Bold,
        )
    }
}
