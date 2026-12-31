package org.megavideoprotect.app

/** Session-only. A tab is scoped to one unlocked library. */
data class ExplorerTab(
    val id: Long,
    val folder: Long,
    val query: String = "",
    val filters: Set<Long> = emptySet(),
    val view: Int = 0,
    val sort: SortKey = SortKey.Name,
    val ascending: Boolean = true,
    val back: List<Long> = emptyList(),
    val forward: List<Long> = emptyList(),
)

data class ExplorerTabs(
    val pages: List<ExplorerTab> = listOf(ExplorerTab(0, 0)),
    val active: Int = 0,
    val nextId: Long = 1,
) {
    val current get() = pages[active]

    fun update(tab: ExplorerTab): ExplorerTabs {
        require(tab.id == current.id)
        return copy(pages = pages.mapIndexed { index, old -> if (index == active) tab else old })
    }

    fun open(folder: Long): ExplorerTabs {
        val next = ExplorerTab(nextId, folder, view = current.view, sort = current.sort, ascending = current.ascending)
        return copy(pages = pages + next, active = pages.size, nextId = nextId + 1)
    }

    fun close(index: Int): ExplorerTabs {
        if (pages.size == 1 || index !in pages.indices) return this
        val remaining = pages.filterIndexed { i, _ -> i != index }
        val selected = if (index < active) active - 1 else active.coerceAtMost(remaining.lastIndex)
        return copy(pages = remaining, active = selected)
    }

    fun visit(folder: Long): ExplorerTabs {
        if (current.folder == folder) return this
        return update(current.copy(folder = folder, back = (current.back + current.folder).takeLast(100), forward = emptyList()))
    }

    fun step(previous: Boolean): ExplorerTabs {
        val tab = current
        val history = if (previous) tab.back else tab.forward
        val target = history.lastOrNull() ?: return this
        return update(if (previous) tab.copy(folder = target, back = history.dropLast(1), forward = tab.forward + tab.folder)
            else tab.copy(folder = target, back = tab.back + tab.folder, forward = history.dropLast(1)))
    }

    fun reconcile(folders: Set<Long>): ExplorerTabs {
        fun valid(id: Long) = id == 0L || id in folders
        return copy(pages = pages.map { tab ->
            tab.copy(folder = tab.folder.takeIf(::valid) ?: 0L,
                back = tab.back.filter(::valid), forward = tab.forward.filter(::valid))
        })
    }
}
