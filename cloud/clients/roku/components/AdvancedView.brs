sub init()
    m.menu = m.top.findNode("menu")
    m.detailText = m.top.findNode("detailText")
    m.notice = m.top.findNode("notice")
    m.prompt = m.top.findNode("prompt")

    m.flow = ""
    m.step = 0
    m.draft = {}
    m.ids = []
    m.noticeTimer = invalid

    m.menu.observeField("itemSelected", "onSelected")
    m.menu.observeField("itemFocused", "onFocused")
    m.prompt.observeField("result", "onPrompt")
end sub

sub onActive()
    if m.top.active then
        m.top.visible = true
        buildMenu()
        m.menu.setFocus(true)
    else
        m.top.visible = false
    end if
end sub

function onKeyEvent(key as string, press as boolean) as boolean
    if not press then return false
    if key = "back" then
        m.top.closeRequested = true
        return true
    end if
    return false
end function

' Menu
' ------------------------
sub buildMenu()
    root = CreateObject("roSGNode", "ContentNode")
    m.ids = []

    addItem(root, "run", "Run custom project...")
    if SeTrim(SeRegRead("project", "")) <> "" then addItem(root, "last", "Run last custom project")
    addItem(root, "servers", "ScratchBox servers...")
    addItem(root, "reset", "Reset ScratchBox servers to defaults")
    addItem(root, "back", "Back to projects")

    m.menu.content = root
    m.menu.jumpToItem = 0
    refreshDetail(0)
end sub

sub addItem(root as object, id as string, title as string)
    node = CreateObject("roSGNode", "ContentNode")
    node.title = title
    root.appendChild(node)
    m.ids.Push(id)
end sub

sub onFocused(evt as object)
    refreshDetail(SeInt(evt.GetData(), 0))
end sub

sub refreshDetail(index as integer)
    if index < 0 or index >= m.ids.Count() then return
    id = m.ids[index]
    text = ""
    if id = "run" then
        text = "The original SE! Cloud pipeline." + chr(10) + chr(10) + "Enter a gateway URL, an optional bearer token and the URL of a .sb3 project. The gateway (not this Roku) downloads the project, so the URL must be reachable from the gateway." + chr(10) + chr(10) + "Back at any step cancels."
    else if id = "last" then
        text = "Runs the saved custom setup again:" + chr(10) + chr(10) + "Gateway: " + SeNormalizeGateway(SeRegRead("gateway", "")) + chr(10) + "Project: " + SeTruncate(SeRegRead("project", ""), 120)
    else if id = "servers" then
        token = "none"
        if SeRegRead("sbToken", "") <> "" then token = "set"
        text = "Servers used by the project browser." + chr(10) + chr(10) + "API: " + currentApi() + chr(10) + "Gateway: " + currentGateway() + chr(10) + "Token: " + token
    else if id = "reset" then
        text = "Restores the defaults:" + chr(10) + chr(10) + "API: " + SeDefaultApi() + chr(10) + "Gateway: " + SeDefaultGateway() + chr(10) + "Token: none"
    else
        text = ""
    end if
    m.detailText.text = text
end sub

function currentApi() as string
    return SeNormalizeApi(SeRegRead("sbApi", ""))
end function

function currentGateway() as string
    return SeNormalizeGateway(SeRegRead("sbGateway", ""))
end function

sub onSelected(evt as object)
    index = SeInt(evt.GetData(), -1)
    if index < 0 or index >= m.ids.Count() then return
    id = m.ids[index]

    if id = "run" then
        m.flow = "custom"
        m.step = 1
        gw = SeRegRead("gateway", "")
        if SeTrim(gw) = "" then gw = currentGateway()
        m.draft = {
            gateway: gw
            token: SeRegRead("token", "")
            project: SeRegRead("project", "")
        }
        showStep()
    else if id = "last" then
        runCustom(SeRegRead("gateway", ""), SeRegRead("token", ""), SeRegRead("project", ""))
    else if id = "servers" then
        m.flow = "servers"
        m.step = 1
        m.draft = {
            api: currentApi()
            gateway: currentGateway()
            token: SeRegRead("sbToken", "")
        }
        showStep()
    else if id = "reset" then
        SeRegWrite("sbApi", "")
        SeRegWrite("sbGateway", "")
        SeRegWrite("sbToken", "")
        m.top.settingsChanged = true
        refreshDetail(index)
        showNotice("ScratchBox servers reset to defaults.")
    else if id = "back" then
        m.top.closeRequested = true
    end if
end sub

' Wizards
' ------------------------
sub showStep()
    if m.flow = "custom" then
        if m.step = 1 then
            ask("Gateway", "HTTP URL of the SE! Cloud gateway", m.draft.gateway, ["Next", "Cancel"], "generic")
        else if m.step = 2 then
            ask("Token", "Optional bearer token (leave blank if not required)", m.draft.token, ["Next", "Cancel"], "password")
        else if m.step = 3 then
            ask("Project", "URL of the .sb3 project for the gateway to load", m.draft.project, ["Run", "Cancel"], "generic")
        end if
    else if m.flow = "servers" then
        if m.step = 1 then
            ask("ScratchBox API", "Base URL of the ScratchBox API", m.draft.api, ["Next", "Cancel"], "generic")
        else if m.step = 2 then
            ask("ScratchBox gateway", "SE! Cloud gateway that runs ScratchBox projects", m.draft.gateway, ["Next", "Cancel"], "generic")
        else if m.step = 3 then
            ask("Gateway token", "Optional bearer token (leave blank if not required)", m.draft.token, ["Save", "Cancel"], "password")
        end if
    end if
end sub

sub ask(title as string, hint as string, value as string, buttons as object, domain as string)
    m.prompt.request = { tag: "wizard", title: title, hint: hint, value: value, buttons: buttons, domain: domain }
end sub

sub onPrompt(evt as object)
    r = evt.GetData()
    if type(r) <> "roAssociativeArray" then return

    if SeInt(r.button, -1) <> 0 then
        ' Cancel / Back: nothing is saved.
        m.flow = ""
        m.step = 0
        m.menu.setFocus(true)
        return
    end if

    text = SeStr(r.text, "")

    if m.flow = "custom" then
        if m.step = 1 then
            m.draft.gateway = text
        else if m.step = 2 then
            m.draft.token = text
        else if m.step = 3 then
            m.draft.project = text
            m.flow = ""
            m.step = 0
            runCustom(m.draft.gateway, m.draft.token, m.draft.project)
            return
        end if
        m.step = m.step + 1
        showStep()
    else if m.flow = "servers" then
        if m.step = 1 then
            m.draft.api = text
        else if m.step = 2 then
            m.draft.gateway = text
        else if m.step = 3 then
            m.draft.token = text
            SeRegWrite("sbApi", SeNormalizeApi(m.draft.api))
            SeRegWrite("sbGateway", SeNormalizeGateway(m.draft.gateway))
            SeRegWrite("sbToken", m.draft.token)
            m.flow = ""
            m.step = 0
            m.top.settingsChanged = true
            m.menu.setFocus(true)
            refreshDetail(m.menu.itemFocused)
            showNotice("ScratchBox servers saved.")
            return
        end if
        m.step = m.step + 1
        showStep()
    else
        m.menu.setFocus(true)
    end if
end sub

sub runCustom(gateway as string, token as string, project as string)
    project = SeTrim(project)
    if project = "" then
        m.menu.setFocus(true)
        showNotice("Project URL is required.")
        return
    end if

    ' Same registry keys as the original client.
    SeRegWrite("gateway", gateway)
    SeRegWrite("token", token)
    SeRegWrite("project", project)

    m.menu.setFocus(true)
    m.top.runRequested = {
        gateway: SeNormalizeGateway(gateway)
        token: SeTrim(token)
        project: project
        title: "Custom project"
        restart: true
    }
end sub

sub showNotice(text as string)
    m.notice.text = text
    timer = CreateObject("roSGNode", "Timer")
    timer.duration = 4
    timer.repeat = false
    timer.observeField("fire", "onNoticeTimeout")
    m.noticeTimer = timer
    timer.control = "start"
end sub

sub onNoticeTimeout()
    m.notice.text = ""
    m.noticeTimer = invalid
end sub
