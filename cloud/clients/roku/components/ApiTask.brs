sub init()
    m.top.functionName = "runRequest"
end sub

sub runRequest()
    url = m.top.url
    if url = "" then
        finish(0, "No URL", invalid)
        return
    end if

    port = CreateObject("roMessagePort")
    xfer = CreateObject("roUrlTransfer")
    if xfer = invalid then
        finish(0, "roUrlTransfer is unavailable", invalid)
        return
    end if

    xfer.SetMessagePort(port)
    xfer.SetUrl(url)
    xfer.AddHeader("Accept", "application/json")
    xfer.RetainBodyOnError(true)
    xfer.EnableEncodings(true)
    if Left(LCase(url), 8) = "https://" then
        xfer.SetCertificatesFile("common:/certs/ca-bundle.crt")
        xfer.InitClientCertificates()
        xfer.EnablePeerVerification(true)
        xfer.EnableHostVerification(true)
    end if

    if not xfer.AsyncGetToString() then
        finish(0, "Could not start the request", invalid)
        return
    end if

    timeout = m.top.timeoutMs
    if timeout < 1000 then timeout = 15000
    msg = wait(timeout, port)
    if msg = invalid then
        xfer.AsyncCancel()
        finish(0, "Request timed out", invalid)
        return
    end if
    if type(msg) <> "roUrlEvent" then
        finish(0, "Unexpected response", invalid)
        return
    end if

    code = msg.GetResponseCode()
    body = msg.GetString()
    if code >= 200 and code < 300 then
        data = ParseJson(body)
        if data = invalid then
            finish(code, "Server returned invalid JSON", invalid)
        else
            finish(code, "", data)
        end if
        return
    end if

    detail = msg.GetFailureReason()
    if code > 0 then
        detail = "HTTP " + code.ToStr()
        parsed = ParseJson(body)
        if parsed <> invalid and type(parsed) = "roAssociativeArray" then
            text = SeStr(parsed.statusMessage, "")
            if text = "" then text = SeStr(parsed.message, "")
            if text <> "" then detail = detail + ": " + text
        end if
    end if
    if detail = "" then detail = "Network error"
    finish(code, detail, invalid)
end sub

sub finish(code as integer, errorText as string, data as dynamic)
    res = {
        tag: m.top.tag
        ok: (errorText = "")
        code: code
        error: errorText
    }
    if data <> invalid then res.data = data
    m.top.result = res
end sub
