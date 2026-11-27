package com.consulationbei.app.core

import org.json.JSONArray
import org.json.JSONObject

/** 主干推送的工作台快照（AR-63），腿只按快照重绘，不自己维护业务状态。 */
data class Highlight(val quote: String, val bubbleId: String, val green: Int, val orange: Int, val grey: Boolean)

data class Utterance(
    val id: String, val kind: String, val text: String, val label: String, val labelSource: String,
    val labelGrey: Boolean, val speaker: Int, val low: Boolean, val revised: Boolean, val start: Long, val end: Long,
    val highlights: List<Highlight>,
    val uid: String = id, val part: Boolean = false, // DA-30：一句话拆成几段时，各段共用原句 uid
    val cloud: Boolean = false, // DA-34：显示的是云端转写
    val review: String = "", // DA-42：draft / review / timeout
)

data class ConflictRef(val id: String, val conflictId: String, val level: Int, val reason: String)
data class Detail(val disease: String, val level: Int, val reason: String)

data class Bubble(
    val id: String, val text: String, val kind: String, val status: String, val source: String, val section: String,
    val green: Int, val orange: Int, val grey: Boolean, val conflictsWith: List<ConflictRef>, val detail: List<Detail>,
    val credibility: String, val basis: String, val mustExclude: Boolean, val reappeared: Boolean, val disease: String,
    val level: Int, val origin: String,
)

data class Ref(val id: String, val text: String)
data class Suspect(val bubbleId: String, val disease: String, val accepted: Boolean, val level: Int, val supporting: List<Ref>, val grey: Boolean, val fromSummary: Boolean)
data class ConflictGroup(val bubbleId: String, val text: String, val orange: Int, val with: List<Pair<Ref, Int>>, val grey: Boolean)
data class FollowGroup(val conflictId: String, val directions: List<String>)
data class Section(val key: String, val title: String, val required: Boolean, val text: String, val source: String,
                   val confirmed: Boolean, val locked: Boolean, val aiPending: String?, val lines: Int = 3)
data class RedFlag(val text: String, val level: String, val ack: Boolean)
data class TimePoint(val label: String, val value: String, val conflicting: Boolean)
data class Image(val id: String, val path: String, val ocr: String, val ocrStatus: String, val ai: String, val aiStatus: String)
data class LinkRef(val id: String, val seq: Int, val startedAt: Long, val chief: String, val dx: String)
data class Doc(val kind: String, val title: String, val text: String, val source: String)
data class Instruction(val text: String, val status: String, val reply: String)
data class WritingStatus(val state: String, val text: String)

data class Snap(
    val modeState: String, val aiEnabled: Boolean, val aiActive: Boolean, val agentRunning: Boolean, val apiConfigured: Boolean,
    val recordingOn: Boolean, val recordingSince: Long, val needsNotice: Boolean,
    val recordingHealthy: Boolean, val stalledSince: Long, val recordingGaps: Int, val asrGaps: Int, val asrBacklogMs: Long,
    val asrReady: Boolean, val asrError: String, val partial: String,
    val encounterId: String, val seq: Int, val title: String, val startedAt: Long, val links: List<LinkRef>,
    val utterances: List<Utterance>, val coloringActive: Boolean, val bubbles: List<Bubble>,
    val followups: Map<String, List<FollowGroup>>, val suspects: List<Suspect>, val unassigned: List<Ref>,
    val conflictGroups: List<ConflictGroup>, val redFlags: List<RedFlag>, val timePoints: List<TimePoint>,
    val images: List<Image>, val sections: List<Section>, val templateName: String,
    val splitSuggestion: JSONObject?, val lastSplit: JSONObject?, val busy: Set<String>,
    val visionWarned: Boolean, val devTools: Boolean, val autoSplit: Boolean, val documents: List<Doc>,
    val instructions: List<Instruction>, val writing: Map<String, WritingStatus>,
    val apiHasKey: Boolean, val denoise: String, val voiceEnhance: Boolean, val systemNs: Boolean, val systemAgc: Boolean,
) {
    fun bubble(id: String) = bubbles.firstOrNull { it.id == id }

    companion object {
        private fun JSONArray?.objs(): List<JSONObject> =
            if (this == null) emptyList() else (0 until length()).mapNotNull { optJSONObject(it) }

        private fun JSONArray?.strs(): List<String> =
            if (this == null) emptyList() else (0 until length()).map { optString(it) }

        fun parse(o: JSONObject): Snap {
            val mode = o.optJSONObject("mode") ?: JSONObject()
            val rec = o.optJSONObject("recording") ?: JSONObject()
            val asr = o.optJSONObject("asr") ?: JSONObject()
            val enc = o.optJSONObject("encounter") ?: JSONObject()
            val emr = o.optJSONObject("emr") ?: JSONObject()
            val split = o.optJSONObject("split") ?: JSONObject()
            val settings = o.optJSONObject("settings") ?: JSONObject()
            val follow = o.optJSONObject("followups") ?: JSONObject()
            val docs = o.optJSONObject("documents") ?: JSONObject()
            return Snap(
                modeState = mode.optString("state", "basic"),
                aiEnabled = mode.optBoolean("aiEnabled"),
                aiActive = mode.optBoolean("active"),
                agentRunning = mode.optBoolean("agent"),
                apiConfigured = mode.optBoolean("configured"),
                recordingOn = rec.optBoolean("on"),
                recordingSince = rec.optLong("since"),
                needsNotice = rec.optBoolean("needsNotice"),
                recordingHealthy = rec.optBoolean("healthy", true),
                stalledSince = rec.optLong("stalledSince"),
                recordingGaps = rec.optJSONArray("gaps")?.length() ?: 0,
                asrGaps = asr.optJSONArray("gaps")?.length() ?: 0,
                asrBacklogMs = asr.optLong("backlogMs"),
                asrReady = asr.optBoolean("ready"),
                asrError = asr.optString("error"),
                partial = o.optString("partial"),
                encounterId = enc.optString("id"),
                seq = enc.optInt("seq"),
                title = enc.optString("title", "病患${enc.optInt("seq")}"),
                startedAt = enc.optLong("startedAt"),
                links = enc.optJSONArray("links").objs().map {
                    val b = it.optJSONObject("brief") ?: JSONObject()
                    LinkRef(it.optString("id"), it.optInt("seq"), it.optLong("startedAt"), b.optString("chief"), b.optString("dx"))
                },
                utterances = o.optJSONArray("utterances").objs().map { u ->
                    Utterance(
                        u.optString("id"), u.optString("kind", "speech"), u.optString("text"), u.optString("label"),
                        u.optString("labelSource"), u.optBoolean("labelGrey"), u.optInt("speaker"), u.optBoolean("low"),
                        u.optBoolean("revised"), u.optLong("start"), u.optLong("end"),
                        u.optJSONArray("highlights").objs().map {
                            Highlight(it.optString("quote"), it.optString("bubbleId"), it.optInt("green"), it.optInt("orange"), it.optBoolean("grey"))
                        },
                        u.optString("uid", u.optString("id")), u.optBoolean("part"), u.optString("src") == "cloud",
                        u.optString("review"),
                    )
                },
                coloringActive = o.optBoolean("coloringActive"),
                bubbles = o.optJSONArray("bubbles").objs().map { b ->
                    Bubble(
                        b.optString("id"), b.optString("text"), b.optString("kind", "keyword"), b.optString("status"),
                        b.optString("source"), b.optString("section"), b.optInt("green"), b.optInt("orange"), b.optBoolean("grey"),
                        b.optJSONArray("conflictsWith").objs().map {
                            ConflictRef(it.optString("id"), it.optString("conflictId"), it.optInt("level"), it.optString("reason"))
                        },
                        b.optJSONArray("detail").objs().map { Detail(it.optString("disease"), it.optInt("level"), it.optString("reason")) },
                        b.optString("credibility"), b.optString("basis"), b.optBoolean("mustExclude"), b.optBoolean("reappeared"),
                        b.optString("disease"), b.optInt("level"), b.optString("origin"),
                    )
                },
                followups = follow.keys().asSequence().associateWith { k ->
                    follow.optJSONArray(k).objs().map { FollowGroup(it.optString("conflictId"), it.optJSONArray("directions").strs()) }
                },
                suspects = o.optJSONArray("suspects").objs().map { s ->
                    Suspect(
                        s.optString("bubbleId"), s.optString("disease"), s.optBoolean("accepted"), s.optInt("level"),
                        s.optJSONArray("supporting").objs().map { Ref(it.optString("id"), it.optString("text")) },
                        s.optBoolean("grey"), s.optBoolean("fromSummary"),
                    )
                },
                unassigned = o.optJSONArray("unassigned").objs().map { Ref(it.optString("id"), it.optString("text")) },
                conflictGroups = o.optJSONArray("conflictGroups").objs().map { g ->
                    ConflictGroup(
                        g.optString("bubbleId"), g.optString("text"), g.optInt("orange"),
                        g.optJSONArray("with").objs().map { Ref(it.optString("id"), it.optString("text")) to it.optInt("level") },
                        g.optBoolean("grey"),
                    )
                },
                redFlags = o.optJSONArray("redFlags").objs().map { RedFlag(it.optString("text"), it.optString("level"), it.optBoolean("ack")) },
                timePoints = o.optJSONArray("timePoints").objs().map { TimePoint(it.optString("label"), it.optString("value"), it.optBoolean("conflicting")) },
                images = o.optJSONArray("images").objs().map {
                    Image(it.optString("id"), it.optString("path"), it.optString("ocr"), it.optString("ocrStatus"), it.optString("ai"), it.optString("aiStatus"))
                },
                sections = emr.optJSONArray("sections").objs().map {
                    Section(
                        it.optString("key"), it.optString("title"), it.optBoolean("required"), it.optString("text"),
                        it.optString("source"), it.optBoolean("confirmed"), it.optBoolean("locked"),
                        if (it.has("aiPending")) it.optString("aiPending") else null,
                        it.optInt("lines", 3),
                    )
                },
                templateName = emr.optString("templateName"),
                splitSuggestion = split.optJSONObject("suggestion"),
                lastSplit = split.optJSONObject("last"),
                busy = (o.optJSONObject("busy") ?: JSONObject()).keys().asSequence().toSet(),
                visionWarned = settings.optBoolean("visionWarned"),
                devTools = settings.optBoolean("devTools"),
                autoSplit = settings.optBoolean("autoSplit", true),
                documents = docs.keys().asSequence().map { k ->
                    val d = docs.optJSONObject(k) ?: JSONObject()
                    Doc(k, d.optString("title"), d.optString("text"), d.optString("source"))
                }.toList(),
                instructions = o.optJSONArray("instructionLog").objs().map {
                    Instruction(it.optString("text"), it.optString("status"), it.optString("reply"))
                },
                writing = o.optJSONObject("writing")?.let { jobs ->
                    jobs.keys().asSequence().associateWith { key -> jobs.getJSONObject(key).let { WritingStatus(it.optString("state"), it.optString("text")) } }
                }.orEmpty(),
                apiHasKey = mode.optBoolean("hasKey"),
                denoise = settings.optString("denoise", "weak"),
                voiceEnhance = settings.optBoolean("voiceEnhance", true),
                systemNs = settings.optBoolean("systemNs"),
                systemAgc = settings.optBoolean("systemAgc"),
            )
        }
    }
}
