sub init()
    m.top.backgroundColor = &h0B0B12FF

    m.bg = m.top.findNode("bg")
    m.logo = m.top.findNode("logo")
    m.browse = m.top.findNode("browse")
    m.detail = m.top.findNode("detail")
    m.advanced = m.top.findNode("advanced")
    m.player = m.top.findNode("player")

    m.view = ""
    m.returnTo = "browse"

    m.logo.observeField("loadStatus", "onLogoStatus")

    m.browse.observeField("projectSelected", "onProjectSelected")
    m.browse.observeField("advancedRequested", "onAdvancedRequested")

    m.detail.observeField("playRequested", "onPlayRequested")
    m.detail.observeField("closeRequested", "onDetailClosed")

    m.advanced.observeField("runRequested", "onCustomRun")
    m.advanced.observeField("settingsChanged", "onSettingsChanged")
    m.advanced.observeField("closeRequested", "onAdvancedClosed")

    m.player.observeField("finished", "onPlayerFinished")

    applyServerSettings()
    showView("browse")
end sub

' Settings
' ------------------------
function sbApi() as string
    return SeNormalizeApi(SeRegRead("sbApi", ""))
end function

function sbGateway() as string
    return SeNormalizeGateway(SeRegRead("sbGateway", ""))
end function

function sbToken() as string
    return SeTrim(SeRegRead("sbToken", ""))
end function

sub applyServerSettings()
    api = sbApi()
    m.browse.apiBase = api
    m.detail.apiBase = api
end sub

sub onSettingsChanged()
    applyServerSettings()
end sub

' Header logo
' ------------------------
sub onLogoStatus(evt as object)
    if evt.GetData() <> "ready" then return
    bw = m.logo.bitmapWidth
    bh = m.logo.bitmapHeight
    if bw <= 0 or bh <= 0 then return
    s = 1.0
    if 420.0 / bw < s then s = 420.0 / bw
    if 72.0 / bh < s then s = 72.0 / bh
    w = bw * s
    h = bh * s
    m.logo.width = w
    m.logo.height = h
    m.logo.translation = [64, 24 + ((72 - h) / 2)]
end sub

' View switching
' ------------------------
sub showView(name as string)
    ' Deactivate whatever is up (the player ends its session when deactivated).
    if m.view <> name then
        if m.view = "browse" then m.browse.active = false
        if m.view = "detail" then m.detail.active = false
        if m.view = "advanced" then m.advanced.active = false
        if m.view = "player" then m.player.active = false
    end if
    m.view = name

    chrome = (name <> "player")
    m.bg.visible = chrome
    m.logo.visible = chrome

    if name = "browse" then
        m.browse.active = true
    else if name = "detail" then
        m.detail.active = true
    else if name = "advanced" then
        m.advanced.active = true
    else if name = "player" then
        m.player.active = true
    end if
end sub

' Navigation
' ------------------------
sub onProjectSelected(evt as object)
    p = evt.GetData()
    if type(p) <> "roAssociativeArray" then return
    showView("detail")
    m.detail.project = p
end sub

sub onDetailClosed()
    showView("browse")
end sub

sub onAdvancedRequested()
    showView("advanced")
end sub

sub onAdvancedClosed()
    showView("browse")
end sub

' ScratchBox project: Play on the detail page.  The gateway
' downloads the file from the ScratchBox API, so hand it the download URL.
sub onPlayRequested(evt as object)
    p = evt.GetData()
    if type(p) <> "roAssociativeArray" then return
    id = SeStr(p.id, "")
    if id = "" then return

    m.returnTo = "browse"
    showView("player")
    m.player.session = {
        gateway: sbGateway()
        token: sbToken()
        project: SeDownloadUrl(sbApi(), id)
        title: SeStr(p.name, "ScratchBox project")
        restart: true
    }
end sub

' Original SE! Cloud pipeline: custom gateway + project URL from Advanced.
sub onCustomRun(evt as object)
    s = evt.GetData()
    if type(s) <> "roAssociativeArray" then return
    m.returnTo = "advanced"
    showView("player")
    m.player.session = s
end sub

sub onPlayerFinished()
    showView(m.returnTo)
end sub
