sub init()
    m.top.functionName = "runTask"
end sub

sub runTask()
    m.gateway = SeNormalizeGateway(m.top.gatewayUrl)
    m.token = SeTrim(m.top.token)
    m.projectUrl = SeTrim(m.top.projectUrl)
    m.clientId = SeSanitizeId(m.top.clientId)
    if m.clientId = "" then m.clientId = "roku-client"
    m.restart = (m.top.restart = true)

    m.port = CreateObject("roMessagePort")
    m.clock = CreateObject("roTimespan")
    m.clock.Mark()

    m.ws = invalid
    m.wsSocketId = 0
    m.wsOpen = false
    m.stopping = false
    m.reconnectAt = 0
    m.reconnectDelay = 500
    m.sessionPending = false
    m.sessionStartedAt = 0
    m.urlXfer = invalid
    m.urlIdentity = 0

    m.heldScene = invalid
    m.skipped = 0
    m.skipLogged = 0

    m.inQueue = []
    m.inSeq = 0
    m.inFlight = 0
    m.outSeq = 0
    m.inputSeen = 0

    m.audioRate = 0
    m.audioChannels = 0
    m.audioChunkBytes = 0
    m.audioBytes = invalid
    m.audioQueue = []
    m.audioTrash = []
    m.audioResource = invalid
    m.audioCurrent = ""
    m.audioPlaying = false
    m.audioStartedAt = 0
    m.audioMinMs = 0
    m.audioFileSeq = 0
    m.audioStopSeq = 0

    m.connectionState = "idle"
    m.connectionStatus = ""
    setStatus("idle", "")

    if m.projectUrl = "" then
        setError("Project URL is required")
        return
    end if

    ' roWebSocket is the one Roku API this client cannot replace.  It was added
    ' in Roku OS 16.0; on older firmware CreateObject returns invalid.
    probe = CreateObject("roWebSocket")
    if probe = invalid then
        setError("SE! Cloud requires Roku OS 16.0 or newer (roWebSocket is unavailable).")
        return
    end if
    probe = invalid

    ' Wake the loop as soon as the render thread acks a batch or posts input,
    ' instead of waiting for the next poll tick.
    m.top.observeField("ack", m.port)
    m.top.observeField("outboxSeq", m.port)
    m.top.observeField("inputSeq", m.port)
    m.top.observeField("command", m.port)

    connectSession()

    while not m.stopping
        msg = wait(20, m.port)

        ' Drain everything that is already waiting so superseded scene frames
        ' can be dropped before they cost a JSON parse and a render.
        budget = nowMs() + 40
        count = 0
        while msg <> invalid
            handleMessage(msg)
            count = count + 1
            if m.stopping or count >= 400 or nowMs() > budget then exit while
            msg = m.port.GetMessage()
        end while
        flushHeldScene()

        pollControl()
        pollOutbox()
        pollInput()
        pumpInbox()
        pollAudio()
        checkReconnect()
    end while

    shutdown()
end sub

function nowMs() as double
    return m.clock.TotalMilliseconds()
end function

sub setStatus(state as string, text as string)
    if m.connectionState <> state then
        m.connectionState = state
        m.top.connectionState = state
    end if
    if m.connectionStatus <> text then
        m.connectionStatus = text
        m.top.connectionStatus = text
    end if
end sub

sub setError(text as string)
    setStatus("error", text)
    print "[SE! Cloud] "; text
    m.stopping = true
end sub

' Create session
' ------------------------
sub connectSession()
    if m.stopping then return
    if m.sessionPending then return

    m.sessionPending = true
    m.sessionStartedAt = nowMs()
    setStatus("creating", "Creating session...")

    xfer = CreateObject("roUrlTransfer")
    if xfer = invalid then
        m.sessionPending = false
        scheduleReconnect("roUrlTransfer is unavailable")
        return
    end if

    ' Build with indexed assignment: BrightScript lowercases keys created by
    ' an AA literal or dot assignment, which would serialize this as
    ' "projecturl"/"clientid".  The gateway matches those keys case-sensitively.
    body = {}
    body["clientId"] = m.clientId
    body["projectUrl"] = m.projectUrl
    body["restart"] = m.restart
    m.restart = false

    xfer.SetMessagePort(m.port)
    xfer.SetUrl(m.gateway + "/api/sessions")
    xfer.AddHeader("Content-Type", "application/json")
    xfer.AddHeader("Accept", "application/json")
    if m.token <> "" then xfer.AddHeader("Authorization", "Bearer " + m.token)

    low = LCase(m.gateway)
    if Left(low, 8) = "https://" then
        xfer.SetCertificatesFile("common:/certs/ca-bundle.crt")
        xfer.EnablePeerVerification(true)
        xfer.EnableHostVerification(true)
    end if

    m.urlXfer = xfer
    m.urlIdentity = xfer.GetIdentity()
    ok = xfer.AsyncPostFromString(FormatJson(body))
    if not ok then
        m.urlXfer = invalid
        m.sessionPending = false
        scheduleReconnect("Could not start the session request")
    end if
end sub

sub handleUrlEvent(msg as object)
    if m.urlXfer = invalid then return
    if msg.GetSourceIdentity() <> m.urlIdentity then return

    code = msg.GetResponseCode()
    body = msg.GetString()
    m.urlXfer = invalid
    m.sessionPending = false

    if code = 200 or code = 201 then
        data = ParseJson(body)
        if data = invalid or type(data) <> "roAssociativeArray" then
            scheduleReconnect("Gateway returned an invalid session response")
            return
        end if

        sid = SeStr(data.id, "")
        if sid <> "" then m.top.sessionId = sid

        path = SeStr(data.wsUrl, "")
        if path = "" then
            scheduleReconnect("Gateway did not return a WebSocket URL")
            return
        end if
        openSocket(path)
        return
    end if

    detail = SeStr(body, "")
    parsed = ParseJson(detail)
    if parsed <> invalid and type(parsed) = "roAssociativeArray" then
        if parsed.error <> invalid then
            if SeStr(parsed.error, "") <> "" then
                detail = SeStr(parsed.error, "")
            else
                detail = FormatJson(parsed.error)
            end if
        end if
    end if
    if detail = "" then detail = "no response body"
    message = "Session request failed (HTTP " + code.ToStr() + "): " + SeTruncate(detail, 180)

    if code = 400 or code = 401 or code = 403 or code = 404 then
        setError(message)
    else
        scheduleReconnect(message)
    end if
end sub

sub scheduleReconnect(text as string)
    m.reconnectAt = nowMs() + m.reconnectDelay
    setStatus("reconnecting", text)
    nextDelay = m.reconnectDelay * 2
    if nextDelay > 5000 then nextDelay = 5000
    m.reconnectDelay = nextDelay
end sub

sub checkReconnect()
    if m.stopping then return
    if m.wsOpen then return

    if m.sessionPending then
        if m.sessionStartedAt > 0 and nowMs() - m.sessionStartedAt > 30000 then
            m.sessionPending = false
            m.urlXfer = invalid
            scheduleReconnect("Session request timed out")
        end if
        return
    end if

    if m.reconnectAt <= 0 then return
    if nowMs() < m.reconnectAt then return
    m.reconnectAt = 0
    connectSession()
end sub

' WebSocket
' ------------------------
sub openSocket(path as string)
    closeSocket()

    url = SeWsUrl(m.gateway, path, m.clientId, m.token)
    ws = CreateObject("roWebSocket")
    if ws = invalid then
        setError("roWebSocket is unavailable. SE! Cloud requires Roku OS 16.0 or newer.")
        return
    end if

    ws.SetMessagePort(m.port)
    ws.SetUrl(url)
    ws.SetAutoPingReply(true)
    low = LCase(url)
    if Left(low, 6) = "wss://" then
        ws.SetCertificatesFile("common:/certs/ca-bundle.crt")
        ws.EnablePeerVerification(true)
        ws.EnableHostVerification(true)
    end if
    wsId = ws.GetSocketId()
    m.ws = ws
    m.wsSocketId = wsId
    setStatus("connecting", "Connecting...")

    ok = ws.Open(3000)
    ' roWebSocket objects cannot be compared with <>/=; compare socket ids.
    ' (Open can be pre-empted by a close/stop, which clears m.ws/m.wsSocketId.)
    if m.ws = invalid or m.wsSocketId <> wsId then return
    if ok then
        wsOpened()
    else
        wsClosed("Could not open the WebSocket")
    end if
end sub

sub wsOpened()
    if m.wsOpen then return
    m.wsOpen = true
    m.top.wsOpen = true
    m.reconnectAt = 0
    m.reconnectDelay = 500
    ' Force the current input snapshot to be sent again after a reconnect.
    m.inputSeen = -1
    setStatus("connected", "Connected")
end sub

sub wsClosed(reason as string)
    m.heldScene = invalid
    ws = m.ws
    m.wsOpen = false
    m.top.wsOpen = false
    m.wsSocketId = 0
    m.ws = invalid
    if ws <> invalid then ws.Close(1000, "reconnecting")
    resetAudio()
    if m.stopping then return
    if reason = "" then reason = "WebSocket closed"
    scheduleReconnect(reason)
end sub

sub closeSocket()
    m.heldScene = invalid
    ws = m.ws
    m.ws = invalid
    m.wsSocketId = 0
    m.wsOpen = false
    m.top.wsOpen = false
    if ws <> invalid then
        ws.Close(1000, "client closing")
    end if
end sub

sub handleMessage(msg as object)
    t = type(msg)
    if t = "roUrlEvent" then
        handleUrlEvent(msg)
    else if t = "roWebSocketEvent" then
        handleWsEvent(msg)
    end if
end sub

sub handleWsEvent(msg as object)
    if m.ws = invalid then return
    if msg.GetSocketId() <> m.wsSocketId then return

    eventType = msg.GetType()
    info = msg.GetInfo()

    ' One-time diagnostics so unexpected event shapes show up in the console.
    sig = "type=" + Str(eventType)
    if type(info) = "roAssociativeArray" then
        for each k in info.Keys()
            sig = sig + " " + k + ":" + type(info[k])
        end for
    end if
    if m.seenEvents = invalid then m.seenEvents = {}
    if not m.seenEvents.DoesExist(sig) then
        m.seenEvents[sig] = true
        print "[SE! Cloud] ws event "; sig
    end if

    ' Payload first: whatever the numeric type is, JSON text goes to handleText
    ' and binary frames go to handleAudio.
    if type(info) = "roAssociativeArray" then
        for each k in info.Keys()
            v = info[k]
            tv = type(v)
            if tv = "String" or tv = "roString" then
                if Left(v, 1) = "{" then
                    if isSceneText(v) then
                        ' Latest scene wins; it is parsed after the drain.
                        if m.heldScene <> invalid then noteSkipped()
                        m.heldScene = v
                    else
                        handleText(v)
                    end if
                    return
                end if
            else if tv = "roByteArray" then
                handleAudio(v)
                return
            end if
        end for
    end if

    if eventType = 1 then
        wsOpened()
    else if eventType = 2 or eventType = 3 then
        reason = "WebSocket closed"
        if type(info) = "roAssociativeArray" then
            if eventType = 3 and info.ErrorMsg <> invalid and info.ErrorMsg <> "" then
                reason = info.ErrorMsg
            else if info.Reason <> invalid and info.Reason <> "" then
                reason = info.Reason
            else if info.Code <> invalid then
                reason = "WebSocket closed (code " + info.Code.ToStr() + ")"
            end if
        end if
        wsClosed(reason)
    end if
end sub

function isSceneText(text as string) as boolean
    return Instr(1, Left(text, 48), """type"":""scene""") > 0
end function

sub noteSkipped()
    m.skipped = m.skipped + 1
    if m.skipped - m.skipLogged >= 60 then
        m.skipLogged = m.skipped
        print "[SE! Cloud] skipped stale scene frames: "; m.skipped
    end if
end sub

sub flushHeldScene()
    if m.heldScene = invalid then return
    text = m.heldScene
    m.heldScene = invalid
    handleText(text)
end sub

sub handleText(text as string)
    obj = ParseJson(text)
    if obj = invalid or type(obj) <> "roAssociativeArray" then return
    kind = SeStr(obj.type, "")
    if m.textLogged = invalid then m.textLogged = 0
    if m.textLogged < 15 and kind <> "pong" and kind <> "ping" then
        m.textLogged = m.textLogged + 1
        print "[SE! Cloud] rx text: "; kind; " ("; Len(text); " bytes)"
    end if
    if kind = "pong" then return
    if kind = "ping" then return
    if m.textLogged >= 15 and kind <> "asset" and kind <> "scene" and kind <> "pen" and kind <> "session" then
        print "[SE! Cloud] rx "; Left(text, 200)
    end if

    if kind = "error" then
        setStatus("error", SeStr(obj.message, "Runtime error"))
    else if kind = "exit" then
        setStatus("exited", "Session ended: " + SeStr(obj.reason, "exit"))
    else if kind = "session" then
        state = SeStr(obj.state, "")
        if state = "error" then
            setStatus("error", SeStr(obj.error, "Session error"))
        else if state = "stopped" then
            setStatus("exited", "Session stopped")
        else if m.wsOpen and m.connectionState <> "connected" then
            setStatus("connected", "Connected")
        end if
    end if

    enqueue(obj)
end sub

' Inbox (task -> scene) and outbox (scene -> task)
' ------------------------
sub enqueue(msg as object)
    if msg.type = "scene" then
        i = m.inQueue.Count() - 1
        while i >= 0
            if m.inQueue[i].type = "scene" then
                m.inQueue.Delete(i)
                noteSkipped()
            end if
            i = i - 1
        end while
    end if

    m.inQueue.Push(msg)

    while m.inQueue.Count() > 2000
        removed = false
        i = 0
        while i < m.inQueue.Count()
            if m.inQueue[i].type = "scene" then
                m.inQueue.Delete(i)
                removed = true
                exit while
            end if
            i = i + 1
        end while
        if not removed then m.inQueue.Delete(0)
    end while
end sub

sub pumpInbox()
    if m.inFlight > 0 then
        if m.top.ack >= m.inFlight then
            m.inFlight = 0
        else
            return
        end if
    end if
    if m.inQueue.Count() = 0 then return

    batch = []
    n = 0
    while m.inQueue.Count() > 0 and n < 12
        batch.Push(m.inQueue.Shift())
        n = n + 1
    end while

    m.inSeq = m.inSeq + 1
    m.inFlight = m.inSeq
    m.top.inbox = batch
    m.top.inboxSeq = m.inSeq
end sub

sub pollOutbox()
    seq = m.top.outboxSeq
    if seq <= m.outSeq then return
    if not m.wsOpen or m.ws = invalid then return

    batch = m.top.outbox
    if type(batch) = "roArray" then
        for each item in batch
            if not wsSend(FormatJson(item)) then
                wsClosed("WebSocket send failed")
                return
            end if
        end for
    end if

    m.outSeq = seq
    m.top.outboxAck = seq
end sub

sub pollInput()
    seq = m.top.inputSeq
    if seq = m.inputSeen then return
    if not m.wsOpen or m.ws = invalid then return

    text = m.top.inputJson
    if text = "" then
        m.inputSeen = seq
        return
    end if
    if wsSend(text) then
        m.inputSeen = seq
    else
        wsClosed("WebSocket input send failed")
    end if
end sub

' roWebSocket.Send returns an implementation-defined result object on Roku OS
' 16.  Treat only an explicit false/zero as a failure; transport errors are
' also reported through Closed/Error events.
function wsSend(text as string) as boolean
    if m.ws = invalid then return false

    result = m.ws.Send(text, 0)
    t = type(result)
    if m.sendLogs = invalid then m.sendLogs = 0
    if m.sendLogs < 12 and Left(text, 8) <> "{""type""" + ":""input""" then
        m.sendLogs = m.sendLogs + 1
        print "[SE! Cloud] ws send: "; Left(text, 160); " -> "; t; " "; Left(FormatJson(result), 100)
    end if
    if t = "Boolean" then return result
    if t = "Integer" or t = "roInt" then return result <> 0
    if t = "roAssociativeArray" then
        for each key in ["success", "ok", "result", "Success", "OK", "Result"]
            if result.DoesExist(key) then
                value = result[key]
                if type(value) = "Boolean" then return value
                if type(value) = "Integer" or type(value) = "roInt" then return value <> 0
            end if
        end for
    end if
    return true
end function

sub pollControl()
    if m.top.command = "stop" then m.stopping = true
end sub

' Audio
' ------------------------
sub handleAudio(data as object)
    if not m.top.audioEnabled then return
    count = data.Count()
    if count < 8 then return

    rate = readU32LE(data, 0)
    channels = readU16LE(data, 4)
    if rate <= 0 or channels <= 0 or channels > 8 then return

    if rate <> m.audioRate or channels <> m.audioChannels then
        if m.audioBytes <> invalid and m.audioBytes.Count() > 0 then flushAudio()
        m.audioRate = rate
        m.audioChannels = channels
        m.audioBytes = CreateObject("roByteArray")
        m.audioChunkBytes = Int(rate * channels * 2 * 0.25)
        if m.audioChunkBytes < 2048 then m.audioChunkBytes = 2048
    end if

    if m.audioBytes = invalid then m.audioBytes = CreateObject("roByteArray")
    m.audioBytes.Append(data.Slice(8, count))

    while m.audioBytes.Count() >= m.audioChunkBytes
        flushAudio()
    end while
end sub

sub flushAudio()
    if m.audioBytes = invalid then return
    have = m.audioBytes.Count()
    if have < 2 then return

    block = m.audioChannels * 2
    if block < 2 then block = 2

    want = m.audioChunkBytes
    if want <= 0 then want = have
    if want > have then want = have
    want = want - (want Mod block)
    if want <= 0 then return

    path = "tmp:/secloud-audio-" + m.audioFileSeq.ToStr() + ".wav"
    m.audioFileSeq = m.audioFileSeq + 1

    header = buildWavHeader(m.audioRate, m.audioChannels, want)
    wav = CreateObject("roByteArray")
    wav.Append(header)
    wav.Append(m.audioBytes.Slice(0, want))

    m.audioBytes = m.audioBytes.Slice(want, m.audioBytes.Count())
    if wav.WriteFile(path) then enqueueAudio(path)
end sub

' roAudioResource cannot be created on a Task thread, so playback happens in
' MainScene.  The task only writes WAV chunks and hands the path over through
' task.audioPath.  A path starting with "stop" tells the scene to flush audio.
sub enqueueAudio(path as string)
    if not m.top.audioEnabled or m.top.muted then
        DeleteFile(path)
        return
    end if
    m.top.audioPath = path
end sub

sub pollAudio()
    if not m.top.audioEnabled then
        if m.audioBytes <> invalid then m.audioBytes = invalid
    end if
end sub

sub resetAudio()
    m.audioRate = 0
    m.audioChannels = 0
    m.audioChunkBytes = 0
    m.audioBytes = invalid
    stopAudio()
end sub

sub stopAudio()
    m.audioStopSeq = m.audioStopSeq + 1
    m.top.audioPath = "stop" + m.audioStopSeq.ToStr()
end sub

' WAV
' ------------------------
function readU16LE(data as object, offset as integer) as integer
    if offset + 1 >= data.Count() then return 0
    return data[offset] + data[offset + 1] * 256
end function

function readU32LE(data as object, offset as integer) as integer
    if offset + 3 >= data.Count() then return 0
    return data[offset] + data[offset + 1] * 256 + data[offset + 2] * 65536 + data[offset + 3] * 16777216
end function

function buildWavHeader(rate as integer, channels as integer, dataLen as integer) as object
    header = CreateObject("roByteArray")
    pushAscii(header, "RIFF")
    pushU32(header, 36 + dataLen)
    pushAscii(header, "WAVE")
    pushAscii(header, "fmt ")
    pushU32(header, 16)
    pushU16(header, 1)
    pushU16(header, channels)
    pushU32(header, rate)
    blockAlign = channels * 2
    pushU32(header, rate * blockAlign)
    pushU16(header, blockAlign)
    pushU16(header, 16)
    pushAscii(header, "data")
    pushU32(header, dataLen)
    return header
end function

sub pushAscii(ba as object, text as string)
    for i = 1 to Len(text)
        ba.Push(Asc(Mid(text, i, 1)))
    end for
end sub

sub pushU16(ba as object, value as integer)
    ba.Push(value and &hFF)
    ba.Push(Int(value / 256) and &hFF)
end sub

sub pushU32(ba as object, value as integer)
    ba.Push(value and &hFF)
    ba.Push(Int(value / 256) and &hFF)
    ba.Push(Int(value / 65536) and &hFF)
    ba.Push(Int(value / 16777216) and &hFF)
end sub

' Shutdown
' ------------------------
sub shutdown()
    m.stopping = true
    closeSocket()
    if m.urlXfer <> invalid then
        m.urlXfer.AsyncCancel()
        m.urlXfer = invalid
    end if
    stopAudio()
    m.top.wsOpen = false
    ' Keep a fatal error visible instead of replacing it with a neutral "done".
    if m.connectionState <> "error" then setStatus("done", "")
end sub
