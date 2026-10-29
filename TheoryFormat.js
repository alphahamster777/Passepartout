.pragma library

// Shared by TheoryBlocksView.qml, TheoryTableView.qml, TheoryTableEditor.qml
// and the save path in Main.qml — the formatting rules for a rule set's
// theory blocks (see RuleSet::getTheory() for the block shape).

// Text blocks and table cells take a small Markdown-like subset —
// **bold**, *italic* and lines starting with "- " as bullets — turned into
// StyledText here (Label { textFormat: Text.StyledText }). Every other
// character, including each newline, shows as typed. Full Markdown
// (Text.MarkdownText) isn't used: it joins consecutive lines into one
// paragraph, renders a hard break with a paragraph-sized gap, and would
// reinterpret text written before formatting existed ("#", "1.", "_").
function styledText(text) {
    var lines = (text || "").split("\n")
    var out = ""
    var inList = false
    for (var i = 0; i < lines.length; ++i) {
        var bullet = /^\s*[-•]\s+(.*)$/.exec(lines[i])
        if (bullet) {
            if (!inList) out += "<ul>"
            inList = true
            out += "<li>" + inlineStyles(bullet[1]) + "</li>"
            continue
        }
        if (inList) {
            out += "</ul>"
            inList = false
        } else if (i > 0) {
            out += "<br>"
        }
        out += inlineStyles(lines[i])
    }
    if (inList) out += "</ul>"
    return out
}

// A marker only counts when it hugs its text ("**word**", not "** word **"),
// so a stray "*" such as "2 * 3" stays as typed.
function inlineStyles(line) {
    return line.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;")
        .replace(/\*\*(\S(?:.*?\S)?)\*\*/g, "<b>$1</b>")
        .replace(/\*(\S(?:.*?\S)?)\*/g, "<i>$1</i>")
}

// A "table" block's value is a JSON array of rows, each an array of cell
// strings; row 0 is the header. Anything unparsable falls back to an empty
// table rather than failing to render.
function parseTable(value) {
    var rows
    try {
        rows = JSON.parse(value || "")
    } catch (e) {
        rows = null
    }
    if (!Array.isArray(rows) || rows.length === 0)
        return emptyTable()
    var columnCount = 1
    for (var i = 0; i < rows.length; ++i) {
        if (!Array.isArray(rows[i])) rows[i] = []
        columnCount = Math.max(columnCount, rows[i].length)
    }
    // Ragged rows are padded so every row has the same number of cells.
    return rows.map(function(row) {
        var cells = row.map(function(cell) { return cell === null || cell === undefined ? "" : String(cell) })
        while (cells.length < columnCount) cells.push("")
        return cells
    })
}

function emptyTable() {
    return [["", "", ""], ["", "", ""]]
}

function isTableEmpty(value) {
    return parseTable(value).every(function(row) {
        return row.every(function(cell) { return cell.trim() === "" })
    })
}
