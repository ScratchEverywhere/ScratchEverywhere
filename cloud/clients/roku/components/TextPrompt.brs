' Usage: prompt.request = { tag: "q", title: "...", hint: "...", value: "",
'                           buttons: ["OK", "Cancel"], domain: "generic" }
'        observe prompt.result -> { tag, button, text }

sub init()
    m.dlg = invalid
    m.req = invalid
    m.picked = -1
    m.pickedText = ""
    m.timer = invalid
end sub

sub onRequest(evt as object)
    req = evt.GetData()
    if type(req) <> "roAssociativeArray" then return
    if m.top.busy then return
    m.top.busy = true
    m.req = req

    timer = CreateObject("roSGNode", "Timer")
    timer.duration = 0.2
    timer.repeat = false
    timer.observeField("fire", "onShow")
    m.timer = timer
    timer.control = "start"
end sub

sub onShow()
    m.timer = invalid
    req = m.req
    if req = invalid then
        m.top.busy = false
        return
    end if

    scene = m.top.getScene()
    dlg = CreateObject("roSGNode", "StandardKeyboardDialog")
    if dlg = invalid or scene = invalid then
        m.top.busy = false
        m.top.result = { tag: SeStr(req.tag, ""), button: -1, text: "" }
        return
    end if

    buttons = req.buttons
    if type(buttons) <> "roArray" then buttons = ["OK", "Cancel"]
    domain = SeStr(req.domain, "generic")

    dlg.title = SeStr(req.title, "")
    dlg.message = [SeStr(req.hint, "")]
    dlg.buttons = buttons
    dlg.text = SeStr(req.value, "")
    dlg.keyboardDomain = domain

    m.picked = -1
    m.pickedText = ""
    dlg.observeField("buttonSelected", "onButton")
    dlg.observeField("wasClosed", "onClosed")
    m.dlg = dlg
    scene.dialog = dlg
end sub

sub onButton(evt as object)
    if m.dlg = invalid then return
    m.picked = SeInt(evt.GetData(), -1)
    ' Read the dialog's text directly (same as the original client did).
    text = m.dlg.text
    if text = invalid then text = ""
    m.pickedText = text
    m.dlg.close = true
end sub

sub onClosed()
    scene = m.top.getScene()
    if scene <> invalid then scene.dialog = invalid
    m.dlg = invalid
    tag = ""
    if m.req <> invalid then tag = SeStr(m.req.tag, "")
    m.req = invalid
    m.top.busy = false
    m.top.result = { tag: tag, button: m.picked, text: m.pickedText }
end sub

sub onDismiss()
    if m.dlg <> invalid then m.dlg.close = true
end sub
