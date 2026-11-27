package com.consulationbei.app.ui

import com.consulationbei.app.core.Utterance

private const val MAX_PARAGRAPH_MS = 10_000L
private const val MAX_SPEAKER_GAP_MS = 650L
private const val MAX_UNKNOWN_GAP_MS = 250L
private const val SENTENCE_END = "。！？；…．.!?;"

/** Group adjacent display rows while retaining the original IDs and audio ranges. */
internal fun transcriptParagraphs(utterances: List<Utterance>): List<List<Utterance>> {
    val paragraphs = mutableListOf<MutableList<Utterance>>()
    for (next in utterances) {
        val paragraph = paragraphs.lastOrNull()
        if (paragraph != null && continuesParagraph(paragraph.first(), paragraph.last(), next)) {
            paragraph.add(next)
        } else {
            paragraphs.add(mutableListOf(next))
        }
    }
    return paragraphs
}

private fun continuesParagraph(first: Utterance, previous: Utterance, next: Utterance): Boolean {
    if (previous.kind != "speech" || next.kind != "speech" || previous.part || next.part) return false
    if (previous.revised || next.revised || previous.low || next.low) return false
    if (previous.speaker != next.speaker || previous.label != next.label || previous.labelGrey != next.labelGrey) return false
    if (previous.review != next.review || previous.cloud != next.cloud) return false
    val lastCharacter = previous.text.trimEnd().lastOrNull() ?: return false
    if (lastCharacter in SENTENCE_END || next.text.isBlank()) return false
    if (first.start <= 0 || next.start <= previous.start || next.end < previous.end) return false
    val maxGap = if (next.speaker > 0) MAX_SPEAKER_GAP_MS else MAX_UNKNOWN_GAP_MS
    return next.start - previous.end in -MAX_UNKNOWN_GAP_MS..maxGap && next.end - first.start <= MAX_PARAGRAPH_MS
}

internal fun transcriptSeparator(previous: String, next: String): String {
    fun Char.isAsciiWord() = this in 'a'..'z' || this in 'A'..'Z' || this in '0'..'9'
    return if (previous.lastOrNull()?.isAsciiWord() == true && next.firstOrNull()?.isAsciiWord() == true) " " else ""
}
