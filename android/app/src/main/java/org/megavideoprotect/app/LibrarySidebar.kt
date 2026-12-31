package org.megavideoprotect.app

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp

@Composable
private fun ExplorerAction(label: String, icon: Int, enabled: Boolean = true, click: () -> Unit) {
    IconButton(onClick = click, enabled = enabled, modifier = Modifier.size(48.dp)) {
        Icon(painterResource(icon), label, Modifier.size(19.dp),
            tint = if (enabled) Mvp.title else Mvp.description.copy(alpha = .45f))
    }
}

@Composable
internal fun ExplorerStrip(
    tabs: ExplorerTabs, folders: List<FolderEntry>, onMenu: () -> Unit,
    onSwitch: (Int) -> Unit, onClose: (Int) -> Unit, onAdd: () -> Unit,
    onStep: (Boolean) -> Unit, onDropFolder: (Long) -> Unit,
) {
    val scroll = rememberLazyListState()
    val names = remember(folders) { folders.associate { it.id to it.name } }
    var hovering by remember { mutableStateOf(false) }
    LaunchedEffect(tabs.active, tabs.pages.size) { scroll.scrollToItem(tabs.active) }
    Row(
        Modifier.fillMaxWidth().background(if (hovering) Mvp.selection else Mvp.barBg)
            .vaultDropTarget({ hovering = it }) { event ->
                val payload = dragPayload(event)
                val id = payload?.folders?.singleOrNull()
                if (id != null && id in names && payload.videos.isEmpty()) {
                    onDropFolder(id)
                    true
                } else false
            },
        verticalAlignment = Alignment.CenterVertically,
    ) {
        ExplorerAction("Folders and tools", R.drawable.ic_lucide_folder, click = onMenu)
        ExplorerAction("Back", R.drawable.ic_lucide_chevron_left, tabs.current.back.isNotEmpty()) { onStep(true) }
        ExplorerAction("Forward", R.drawable.ic_lucide_chevron_right, tabs.current.forward.isNotEmpty()) { onStep(false) }
        LazyRow(Modifier.weight(1f), state = scroll, horizontalArrangement = Arrangement.spacedBy(4.dp)) {
            itemsIndexed(tabs.pages, key = { _, tab -> tab.id }) { index, tab ->
                val active = index == tabs.active
                val title = names[tab.folder] ?: "Library"
                Row(
                    Modifier.widthIn(min = 104.dp, max = 188.dp).height(48.dp)
                        .clip(RoundedCornerShape(9.dp))
                        .background(if (active) Mvp.selection else Color.Transparent)
                        .semantics { selected = active }
                        .clickable { onSwitch(index) }.padding(start = 12.dp),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    Text(title, Modifier.weight(1f, fill = false), color = if (active) Mvp.title else Mvp.description,
                        fontSize = 14.sp, fontWeight = FontWeight.Medium, maxLines = 1, overflow = TextOverflow.Ellipsis)
                    if (tabs.pages.size > 1) ExplorerAction("Close $title", R.drawable.ic_lucide_x) { onClose(index) }
                }
            }
        }
        ExplorerAction("New tab", R.drawable.ic_lucide_plus, click = onAdd)
    }
}

private data class Branch(val folder: FolderEntry, val depth: Int, val expandable: Boolean)

@Composable
internal fun LibrarySidebar(
    compact: Boolean, folders: List<FolderEntry>, current: Long, source: String,
    onDismiss: () -> Unit, onFolder: (Long) -> Unit, onNewTab: (Long) -> Unit,
    onNewFolder: () -> Unit, onTransfers: () -> Unit, onSettings: () -> Unit,
    onLock: () -> Unit, onCloud: () -> Unit,
) {
    val parents = remember(folders) { folders.associate { it.id to it.parentId } }
    val children = remember(folders) { folders.groupBy { it.parentId } }
    var expanded by remember { mutableStateOf(setOf(0L)) }
    LaunchedEffect(current, parents) {
        var id = current
        val path = mutableSetOf<Long>()
        while (id != 0L && path.add(id)) id = parents[id] ?: 0L
        expanded = expanded + path + 0L
    }
    val rows = remember(children, expanded, source) {
        buildList {
            val seen = mutableSetOf<Long>()
            val work = ArrayDeque<Branch>()
            work.add(Branch(FolderEntry(0L, 0L, source), 0, children.containsKey(0L)))
            while (work.isNotEmpty()) {
                val row = work.removeLast()
                if (!seen.add(row.folder.id)) continue
                add(row)
                if (row.folder.id in expanded) {
                    children[row.folder.id].orEmpty().sortedByDescending { it.name.lowercase() }.forEach {
                        work.add(Branch(it, row.depth + 1, children.containsKey(it.id)))
                    }
                }
            }
        }
    }
    if (compact) {
        BackHandler(onBack = onDismiss)
        Box(Modifier.fillMaxSize().background(Color.Black.copy(alpha = .45f)).clickable(onClick = onDismiss))
    }
    Column(
        Modifier.fillMaxHeight().width(if (compact) 322.dp else 250.dp).background(Mvp.card)
            .statusBarsPadding().navigationBarsPadding().padding(horizontal = 8.dp),
    ) {
        Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
            Text("Folders", Modifier.weight(1f).padding(start = 12.dp), color = Mvp.title,
                fontSize = 18.sp, fontWeight = FontWeight.SemiBold)
            ExplorerAction("New folder", R.drawable.ic_lucide_plus, click = onNewFolder)
            ExplorerAction("Hide sidebar", R.drawable.ic_lucide_x, click = onDismiss)
        }
        Text("Cloud vaults", Modifier.fillMaxWidth().clickable(onClick = onCloud).padding(14.dp),
            fontWeight = FontWeight.Medium, color = Mvp.accent, fontSize = 15.sp)
        LazyColumn(Modifier.weight(1f)) {
            itemsIndexed(rows, key = { _, row -> row.folder.id }) { _, row ->
                val id = row.folder.id
                val active = current == id
                Row(
                    Modifier.fillMaxWidth().clip(RoundedCornerShape(8.dp))
                        .background(if (active) Mvp.selection else Color.Transparent)
                        .padding(start = (row.depth.coerceAtMost(4) * 10).dp),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    if (row.expandable) {
                        val open = id in expanded
                        ExplorerAction(if (open) "Collapse" else "Expand", if (open)
                            R.drawable.ic_lucide_chevron_down else R.drawable.ic_lucide_chevron_right) {
                            expanded = if (open) expanded - id else expanded + id
                        }
                    } else Spacer(Modifier.width(48.dp))
                    Text(row.folder.name, Modifier.weight(1f).heightIn(min = 48.dp)
                        .clickable { onFolder(id) }.padding(vertical = 12.dp),
                        color = if (active) Mvp.primary else Mvp.text, fontSize = 15.sp,
                        maxLines = 1, overflow = TextOverflow.Ellipsis)
                    ExplorerAction("Open ${row.folder.name} in new tab", R.drawable.ic_lucide_plus) { onNewTab(id) }
                }
            }
        }
        for ((title, action) in listOf("Transfers" to onTransfers, "Settings" to onSettings, "Lock vault" to onLock)) {
            Text(title, Modifier.fillMaxWidth().clickable(onClick = action).padding(14.dp),
                color = Mvp.text, fontSize = 15.sp, fontWeight = FontWeight.Medium)
        }
    }
}
