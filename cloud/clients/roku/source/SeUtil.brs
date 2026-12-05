function SeTrim(value as string) as string
    s = value
    while Len(s) > 0
        c = Left(s, 1)
        if c = " " or c = Chr(9) or c = Chr(10) or c = Chr(13) then
            s = Mid(s, 2)
        else
            exit while
        end if
    end while
    while Len(s) > 0
        c = Right(s, 1)
        if c = " " or c = Chr(9) or c = Chr(10) or c = Chr(13) then
            s = Left(s, Len(s) - 1)
        else
            exit while
        end if
    end while
    return s
end function

function SeDefaultApi() as string
    return "https://scratchbox.dev/api"
end function

function SeDefaultGateway() as string
    return "https://secloud.odysea.us.to"
end function

function SeNormalizeBase(value as string, fallback as string) as string
    s = SeTrim(value)
    if s = "" then return fallback
    while Right(s, 1) = "/"
        s = Left(s, Len(s) - 1)
    end while
    low = LCase(s)
    if Left(low, 7) <> "http://" and Left(low, 8) <> "https://" then
        s = "http://" + s
    end if
    return s
end function

function SeNormalizeGateway(value as string) as string
    return SeNormalizeBase(value, SeDefaultGateway())
end function

function SeNormalizeApi(value as string) as string
    s = SeTrim(value)
    low = LCase(s)
    if s <> "" and Left(low, 7) <> "http://" and Left(low, 8) <> "https://" then s = "https://" + s
    return SeNormalizeBase(s, SeDefaultApi())
end function

function SeResolveUrl(base as string, value as string) as string
    v = SeTrim(value)
    if v = "" then return base
    low = LCase(v)
    if Left(low, 7) = "http://" or Left(low, 8) = "https://" then return v
    if Left(v, 1) = "/" then return base + v
    return base + "/" + v
end function

function SePct(n as integer) as string
    hex = "0123456789ABCDEF"
    hi = Int(n / 16)
    lo = n - (hi * 16)
    return "%" + Mid(hex, hi + 1, 1) + Mid(hex, lo + 1, 1)
end function

' Percent-encodes as UTF-8 so search terms with accents/emoji survive.
function SeUrlEncode(value as string) as string
    out = ""
    for i = 1 to Len(value)
        c = Mid(value, i, 1)
        n = Asc(c)
        safe = (n >= 48 and n <= 57) or (n >= 65 and n <= 90) or (n >= 97 and n <= 122)
        safe = safe or n = 45 or n = 46 or n = 95 or n = 126
        if safe then
            out = out + c
        else if n < 0 then
            ' invalid code point, skip
        else if n < 128 then
            out = out + SePct(n)
        else if n < 2048 then
            out = out + SePct(192 + Int(n / 64)) + SePct(128 + (n mod 64))
        else if n < 65536 then
            out = out + SePct(224 + Int(n / 4096)) + SePct(128 + (Int(n / 64) mod 64)) + SePct(128 + (n mod 64))
        else
            out = out + SePct(240 + Int(n / 262144)) + SePct(128 + (Int(n / 4096) mod 64)) + SePct(128 + (Int(n / 64) mod 64)) + SePct(128 + (n mod 64))
        end if
    end for
    return out
end function

function SeWsUrl(base as string, path as string, clientId as string, token as string) as string
    url = SeResolveUrl(base, path)
    sep = "?"
    if Instr(1, url, "?") > 0 then sep = "&"
    if clientId <> "" then
        url = url + sep + "client=" + SeUrlEncode(clientId)
        sep = "&"
    end if
    if token <> "" then url = url + sep + "token=" + SeUrlEncode(token)
    low = LCase(url)
    if Left(low, 7) = "http://" then
        url = "ws://" + Mid(url, 8)
    else if Left(low, 8) = "https://" then
        url = "wss://" + Mid(url, 9)
    end if
    return url
end function

function SeAssetUrl(base as string, path as string, token as string) as string
    url = SeResolveUrl(base, path)
    if token <> "" then
        sep = "?"
        if Instr(1, url, "?") > 0 then sep = "&"
        url = url + sep + "token=" + SeUrlEncode(token)
    end if
    return url
end function

function SeColor(value as dynamic) as integer
    r = 255
    g = 255
    b = 255
    a = 255
    if value <> invalid then
        t = type(value)
        if t = "roArray" or t = "Array" then
            if value.Count() > 0 then r = Int(SeNum(value[0], 255))
            if value.Count() > 1 then g = Int(SeNum(value[1], 255))
            if value.Count() > 2 then b = Int(SeNum(value[2], 255))
            if value.Count() > 3 then a = Int(SeNum(value[3], 255))
        else if t = "Integer" or t = "Float" or t = "Double" or t = "roInt" or t = "roInteger" or t = "roFloat" or t = "roDouble" then
            return Int(value)
        end if
    end if
    r = SeClampInt(r, 0, 255)
    g = SeClampInt(g, 0, 255)
    b = SeClampInt(b, 0, 255)
    a = SeClampInt(a, 0, 255)
    return (r << 24) or (g << 16) or (b << 8) or a
end function

function SeNum(value as dynamic, fallback as dynamic) as dynamic
    t = type(value)
    if t = "Integer" or t = "Float" or t = "Double" or t = "roInt" or t = "roInteger" or t = "roFloat" or t = "roDouble" then return value
    if t = "LongInteger" or t = "roLongInteger" then return value
    return fallback
end function

function SeInt(value as dynamic, fallback as integer) as integer
    v = SeNum(value, fallback)
    return Int(v)
end function

function SeBool(value as dynamic, fallback as boolean) as boolean
    t = type(value)
    if t = "Boolean" or t = "roBoolean" then return value
    return fallback
end function

function SeStr(value as dynamic, fallback as string) as string
    t = type(value)
    if t = "String" or t = "roString" then return value
    return fallback
end function

function SeClamp(value as dynamic, lo as dynamic, hi as dynamic) as dynamic
    v = value
    if v < lo then v = lo
    if v > hi then v = hi
    return v
end function

function SeClampInt(value as integer, lo as integer, hi as integer) as integer
    v = value
    if v < lo then v = lo
    if v > hi then v = hi
    return v
end function

function SeTruncate(value as string, limit as integer) as string
    if Len(value) <= limit then return value
    if limit <= 3 then return Left(value, limit)
    return Left(value, limit - 3) + "..."
end function

function SeSanitizeId(value as string) as string
    out = ""
    for i = 1 to Len(value)
        c = Mid(value, i, 1)
        n = Asc(c)
        ok = (n >= 48 and n <= 57) or (n >= 65 and n <= 90) or (n >= 97 and n <= 122)
        ok = ok or c = "-" or c = "_"
        if ok then out = out + c
    end for
    if Len(out) > 48 then out = Left(out, 48)
    return out
end function

function SeFontForSize(size as dynamic) as string
    s = SeInt(size, 16)
    if s <= 13 then return "font:SmallSystemFont"
    if s <= 21 then return "font:MediumSystemFont"
    return "font:LargeSystemFont"
end function

function SeBoldFontForSize(size as dynamic) as string
    s = SeInt(size, 16)
    if s <= 13 then return "font:SmallBoldSystemFont"
    if s <= 21 then return "font:MediumBoldSystemFont"
    return "font:LargeBoldSystemFont"
end function

function SeLineCount(value as string) as integer
    count = 1
    for i = 1 to Len(value)
        if Mid(value, i, 1) = Chr(10) then count = count + 1
    end for
    return count
end function

function SeRotation(degrees as dynamic) as float
    ' SceneGraph rotations are radians and positive values are counter-clockwise.
    return -SeNum(degrees, 0) * 3.141592653589793 / 180.0
end function

' ScratchBox
' ------------------------
' Project ids are strings in the API, but be tolerant of numeric ids.
function SeIdStr(value as dynamic) as string
    t = type(value)
    if t = "String" or t = "roString" then return value
    if t = "Integer" or t = "roInt" or t = "roInteger" or t = "LongInteger" or t = "roLongInteger" then return SeTrim(Str(value))
    return ""
end function

function SeThumbnailUrl(api as string, id as string) as string
    return api + "/project/" + SeUrlEncode(id) + "/thumbnail"
end function

' URL the *gateway* fetches to load the project file.
function SeDownloadUrl(api as string, id as string) as string
    return api + "/project/" + SeUrlEncode(id) + "/download"
end function

' Accepts unix seconds or milliseconds and returns YYYY-MM-DD ("" if unknown).
function SeDateText(ts as dynamic) as string
    n = SeNum(ts, 0)
    if n <= 0 then return ""
    if n > 1.0e11 then n = n / 1000
    dt = CreateObject("roDateTime")
    dt.FromSeconds(Int(n))
    return Left(dt.ToISOString(), 10)
end function

' Registry (section "secloud").
' ------------------------
function SeRegRead(key as string, fallback as string) as string
    section = CreateObject("roRegistrySection", "secloud")
    if section = invalid then return fallback
    if section.Exists(key) then return section.Read(key)
    return fallback
end function

sub SeRegWrite(key as string, value as string)
    section = CreateObject("roRegistrySection", "secloud")
    if section = invalid then return
    section.Write(key, value)
    section.Flush()
end sub

function SeClientId() as string
    saved = SeSanitizeId(SeRegRead("clientId", ""))
    if saved <> "" then return saved

    id = ""
    info = CreateObject("roDeviceInfo")
    if info <> invalid then
        channelId = info.GetChannelClientId()
        if type(channelId) = "String" then id = SeSanitizeId(channelId)
    end if
    if id = "" then
        stamp = CreateObject("roDateTime")
        id = "dev" + SeSanitizeId(stamp.AsSeconds().ToStr())
    end if

    id = "roku-" + id
    if Len(id) > 48 then id = Left(id, 48)
    SeRegWrite("clientId", id)
    return id
end function
