package org.megavideoprotect.app

import android.view.ViewGroup
import android.widget.FrameLayout
import androidx.activity.compose.BackHandler
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.ComposeView
import androidx.compose.ui.platform.LocalView
import androidx.compose.ui.window.DialogProperties
import androidx.compose.ui.unit.dp

/** Share the activity window and composition locals, even for nested prompts. */
@Composable
internal fun WindowOverlay(
    onDismissRequest: () -> Unit,
    properties: DialogProperties = DialogProperties(),
    content: @Composable () -> Unit,
) {
    val host = LocalView.current.rootView.findViewById<FrameLayout>(android.R.id.content)
    val composition = rememberCompositionContext()
    val dismiss by rememberUpdatedState(onDismissRequest)
    val body by rememberUpdatedState(content)
    val options by rememberUpdatedState(properties)
    DisposableEffect(host, composition) {
        val overlay = ComposeView(host.context)
        val previous = host.findFocus()
        overlay.setParentCompositionContext(composition)
        overlay.setContent {
            BackHandler { if (options.dismissOnBackPress) dismiss() }
            Box(Modifier.fillMaxSize().background(Color.Black.copy(alpha = 0.54f)),
                contentAlignment = Alignment.Center) {
                Box(Modifier.fillMaxSize().clickable(
                    interactionSource = remember { MutableInteractionSource() },
                    indication = null,
                ) { if (options.dismissOnClickOutside) dismiss() })
                if (options.usePlatformDefaultWidth) {
                    Box(Modifier.systemBarsPadding().imePadding().padding(16.dp)
                        .widthIn(max = 520.dp)) { body() }
                } else body()
            }
        }
        host.addView(overlay, ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT)
        onDispose {
            overlay.disposeComposition()
            host.removeView(overlay)
            if (previous?.isAttachedToWindow == true) previous.requestFocus()
        }
    }
}
