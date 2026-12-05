sub init()
    m.thumb = m.top.findNode("thumb")
    m.buttons = m.top.findNode("buttons")
    m.controls = m.top.findNode("controls")
    m.title = m.top.findNode("title")
    m.meta = m.top.findNode("meta")
    m.tagsLabel = m.top.findNode("tags")
    m.body = m.top.findNode("body")

    m.current = invalid
    m.reqSeq = 0
    m.activeTag = ""
    m.tasks = {}
    m.detail = invalid
    m.state = "idle" ' idle | loading | ready | failed
    m.errorText = ""

    m.buttons.buttons = ["Play"]
    m.buttons.observeField("buttonSelected", "onButton")

    m.controls.text = "Controls" + chr(10) + "OK = A   Arrows = D-pad" + chr(10) + "Play = 1   Rewind = Y   Fast-forward = X   Replay = B" + chr(10) + "* (Options) = menu   Back = quit to projects"
end sub

sub onActive()
    if m.top.active then
        m.top.visible = true
        m.buttons.setFocus(true)
    else
        m.top.visible = false
    end if
end sub

' Loading
' ------------------------
sub onProject(evt as object)
    p = evt.GetData()
    if type(p) <> "roAssociativeArray" then return
    m.current = p
    m.detail = invalid
    m.errorText = ""
    m.state = "loading"

    id = SeStr(p.id, "")
    api = SeNormalizeApi(m.top.apiBase)
    m.thumb.uri = SeThumbnailUrl(api, id)
    m.title.text = SeStr(p.name, "Untitled")
    m.meta.text = ""
    m.tagsLabel.text = ""
    renderBody()

    m.reqSeq = m.reqSeq + 1
    m.activeTag = "project:" + m.reqSeq.ToStr()
    for each key in m.tasks.Keys()
        if m.tasks[key].state = "done" or m.tasks[key].state = "stop" then m.tasks.Delete(key)
    end for
    task = CreateObject("roSGNode", "ApiTask")
    task.url = api + "/project/" + SeUrlEncode(id)
    task.tag = m.activeTag
    task.observeField("result", "onApiResult")
    m.tasks[m.activeTag] = task
    task.control = "RUN"
end sub

sub onApiResult(evt as object)
    r = evt.GetData()
    if type(r) <> "roAssociativeArray" then return
    if SeStr(r.tag, "") <> m.activeTag then return

    if SeBool(r.ok, false) and type(r.data) = "roAssociativeArray" then
        m.detail = r.data
        m.state = "ready"
        applyMeta()
    else
        m.state = "failed"
        m.errorText = SeStr(r.error, "Network error")
    end if
    renderBody()
end sub

sub applyMeta()
    d = m.detail
    if d = invalid then return

    name = SeStr(d.name, "")
    if name <> "" then m.title.text = name

    parts = []
    user = SeStr(d.user, "")
    if user <> "" then parts.Push("by " + user)
    likes = SeInt(d.likes, -1)
    if likes >= 0 then
        if likes = 1 then
            parts.Push("1 like")
        else
            parts.Push(likes.ToStr() + " likes")
        end if
    end if
    updated = SeDateText(d.lastUpdated)
    if updated <> "" then parts.Push("updated " + updated)
    m.meta.text = joinParts(parts, "   |   ")

    tagList = d.tags
    if type(tagList) = "roArray" and tagList.Count() > 0 then
        names = []
        for each t in tagList
            if type(t) = "roString" or type(t) = "String" then names.Push(t)
        end for
        if names.Count() > 0 then m.tagsLabel.text = "Tags: " + joinParts(names, ", ")
    end if
end sub

function joinParts(parts as object, sep as string) as string
    out = ""
    for each p in parts
        if out <> "" then out = out + sep
        out = out + p
    end for
    return out
end function

' Body text (description + comments)
' ------------------------
sub renderBody()
    text = ""
    desc = ""
    if m.detail <> invalid then desc = SeStr(m.detail.description, "")
    if desc = "" and m.current <> invalid then desc = SeStr(m.current.description, "")
    desc = SeTrim(desc)
    if desc = "" then desc = "No description."
    text = desc

    text = text + chr(10) + chr(10) + "------------------------------" + chr(10)

    if m.state = "loading" then
        text = text + "Loading comments..."
    else if m.state = "failed" then
        text = text + "Could not load comments (" + SeTruncate(m.errorText, 80) + ")."
    else
        comments = []
        if m.detail <> invalid and type(m.detail.comments) = "roArray" then comments = m.detail.comments
        visible = []
        for each c in comments
            if type(c) = "roAssociativeArray" then
                if SeTrim(SeStr(c.content, "")) <> "" and c.deleted <> true then visible.Push(c)
            end if
        end for

        text = text + "Comments (" + visible.Count().ToStr() + ")"
        if visible.Count() = 0 then
            text = text + chr(10) + chr(10) + "No comments yet."
        else
            m.shown = {}
            m.visibleComments = visible
            lines = []
            ' Top-level comments first, each followed by its replies.
            for i = 0 to visible.Count() - 1
                if isTopLevel(visible[i]) then appendComment(lines, i, 0)
            end for
            ' Safety net: anything not reached (e.g. reply cycles).
            for i = 0 to visible.Count() - 1
                if not m.shown.DoesExist(i.ToStr()) then appendComment(lines, i, 0)
            end for
            text = text + chr(10) + joinParts(lines, "")
        end if
    end if

    m.body.text = text
end sub

function isTopLevel(c as object) as boolean
    if c.parentId = invalid then return true
    pid = commentKey(c.parentId)
    if pid = "" then return true
    ' A reply whose parent is not in the list is shown at the top level.
    for each p in m.visibleComments
        if commentKey(p.id) = pid or commentKey(p.originalId) = pid then return false
    end for
    return true
end function

function commentKey(value as dynamic) as string
    return SeIdStr(value)
end function

sub appendComment(lines as object, idx as integer, depth as integer)
    key = idx.ToStr()
    if m.shown.DoesExist(key) then return
    m.shown[key] = true

    c = m.visibleComments[idx]
    shownDepth = depth
    if shownDepth > 4 then shownDepth = 4
    indent = ""
    if shownDepth > 0 then indent = String(shownDepth * 3, " ")

    who = SeStr(c.user, "someone")
    if shownDepth > 0 then who = "> " + who
    if c.edited = true then who = who + " (edited)"

    body = SeTrim(SeStr(c.content, ""))
    lines.Push(chr(10) + indent + who + chr(10) + indent + indentLines(body, indent) + chr(10))

    id1 = commentKey(c.id)
    id2 = commentKey(c.originalId)
    for i = 0 to m.visibleComments.Count() - 1
        if not m.shown.DoesExist(i.ToStr()) then
            pid = commentKey(m.visibleComments[i].parentId)
            if pid <> "" then
                if pid = id1 or pid = id2 then appendComment(lines, i, depth + 1)
            end if
        end if
    end for
end sub

function indentLines(text as string, indent as string) as string
    if indent = "" then return text
    return text.Replace(chr(10), chr(10) + indent)
end function

' Input
' ------------------------
sub onButton(evt as object)
    if not m.buttons.isInFocusChain() then return
    if m.current = invalid then return
    m.top.playRequested = m.current
end sub

function onKeyEvent(key as string, press as boolean) as boolean
    if not press then return false

    if key = "back" then
        m.top.closeRequested = true
        return true
    else if key = "right" then
        if m.buttons.isInFocusChain() then
            m.body.setFocus(true)
            return true
        end if
    else if key = "left" then
        if m.body.isInFocusChain() then
            m.buttons.setFocus(true)
            return true
        end if
    end if
    return false
end function
