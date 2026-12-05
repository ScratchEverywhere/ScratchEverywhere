sub Main()
    screen = CreateObject("roSGScreen")
    if screen = invalid then return

    port = CreateObject("roMessagePort")
    screen.SetMessagePort(port)

    globalNode = screen.GetGlobalNode()
    if globalNode <> invalid then
        globalNode.AddFields({ exitApp: false, audioVolume: 80 })
        globalNode.AddField("audioCmd", "string", true)
        globalNode.ObserveField("audioCmd", port)
    end if

    scene = screen.CreateScene("MainScene")
    if scene = invalid then return

    screen.Show()

    audio = {
        queue: []
        res: invalid
        current: ""
        playing: false
        clock: CreateObject("roTimespan")
        volume: 80
    }
    audio.clock.Mark()

    while true
        msg = wait(30, port)

        if globalNode <> invalid then
            if globalNode.exitApp = true then exit while
        end if

        if type(msg) = "roSGScreenEvent" then
            if msg.IsScreenClosed() then exit while
        else if type(msg) = "roSGNodeEvent" then
            if msg.GetField() = "audioCmd" then
                if globalNode <> invalid then audio.volume = globalNode.audioVolume
                audioCommand(audio, msg.GetData())
            end if
        end if

        audioTick(audio)
    end while

    audioStop(audio)
    screen.Close()
end sub

sub audioCommand(audio as object, path as dynamic)
    if type(path) <> "roString" and type(path) <> "String" then return
    if path = "" then return
    if Left(path, 4) = "stop" then
        audioStop(audio)
        return
    end if
    ' Keep latency low: never hold more than two waiting chunks.
    while audio.queue.Count() >= 2
        DeleteFile(audio.queue.Shift())
    end while
    audio.queue.Push(path)
    if not audio.playing then audioPlayNext(audio)
end sub

sub audioPlayNext(audio as object)
    if audio.playing then return
    while audio.queue.Count() > 0
        path = audio.queue.Shift()
        res = CreateObject("roAudioResource", path)
        if res = invalid then
            DeleteFile(path)
        else
            vol = audio.volume
            if vol < 0 or vol > 100 then vol = 80
            res.Trigger(vol, 0)
            audio.res = res
            audio.current = path
            audio.playing = true
            audio.clock.Mark()
            return
        end if
    end while
end sub

sub audioTick(audio as object)
    if not audio.playing then
        if audio.queue.Count() > 0 then audioPlayNext(audio)
        return
    end if
    if audio.clock.TotalMilliseconds() < 60 then return
    if audio.res <> invalid then
        if audio.res.IsPlaying() then return
    end if
    if audio.current <> "" then DeleteFile(audio.current)
    audio.current = ""
    audio.res = invalid
    audio.playing = false
    audioPlayNext(audio)
end sub

sub audioStop(audio as object)
    if audio.res <> invalid then audio.res.Stop()
    audio.res = invalid
    for each path in audio.queue
        DeleteFile(path)
    end for
    audio.queue = []
    if audio.current <> "" then DeleteFile(audio.current)
    audio.current = ""
    audio.playing = false
end sub
