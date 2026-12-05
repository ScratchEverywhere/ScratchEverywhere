sub init()
    m.toolbar = m.top.findNode("toolbar")
    m.info = m.top.findNode("info")
    m.grid = m.top.findNode("grid")
    m.status = m.top.findNode("status")
    m.prompt = m.top.findNode("prompt")

    m.pageSize = 30
    m.query = ""
    m.tags = ""
    m.sortMode = "newest"
    m.page = 0
    m.hasMore = false
    m.loading = false
    m.loaded = false
    m.items = []
    m.reqSeq = 0
    m.activeTag = ""
    m.tasks = {}
    m.lastIndex = 0
    m.errorText = ""

    m.toolbar.buttons = ["Search", "Sort", "Tags", "Advanced"]
    m.toolbar.observeField("buttonSelected", "onToolbar")
    m.grid.observeField("itemSelected", "onGridSelected")
    m.grid.observeField("itemFocused", "onGridFocused")
    m.prompt.observeField("result", "onPrompt")
    updateInfo()
end sub

' Activation
' ------------------------
sub onApiChanged()
    ' Server settings changed in Advanced: start over on next activation.
    m.loaded = false
end sub

sub onActive()
    if m.top.active then
        m.top.visible = true
        if not m.loaded then
            loadPage(true)
        else
            focusDefault()
        end if
    else
        m.top.visible = false
    end if
end sub

sub focusDefault()
    if m.items.Count() > 0 then
        m.grid.setFocus(true)
    else
        m.toolbar.setFocus(true)
    end if
end sub

function onKeyEvent(key as string, press as boolean) as boolean
    if not press then return false

    if key = "up" then
        if m.grid.isInFocusChain() then
            m.toolbar.setFocus(true)
            return true
        end if
    else if key = "down" then
        if m.toolbar.isInFocusChain() and m.items.Count() > 0 then
            m.grid.setFocus(true)
            return true
        end if
    else if key = "options" then
        ' Retry / refresh
        loadPage(true)
        return true
    else if key = "back" then
        if m.query <> "" or m.tags <> "" then
            m.query = ""
            m.tags = ""
            if m.sortMode = "relevance" then m.sortMode = "newest"
            loadPage(true)
            return true
        end if
        return false
    end if
    return false
end function

' Toolbar
' ------------------------
sub onToolbar(evt as object)
    ' ButtonGroup can report a selection when it is first populated.
    if not m.toolbar.isInFocusChain() then return
    index = SeInt(evt.GetData(), -1)
    if index = 0 then
        m.prompt.request = {
            tag: "query"
            title: "Search ScratchBox"
            hint: "Search project names and descriptions (leave empty to show everything)"
            value: m.query
            buttons: ["Search", "Cancel"]
            domain: "generic"
        }
    else if index = 1 then
        cycleSort()
    else if index = 2 then
        m.prompt.request = {
            tag: "tags"
            title: "Filter by tags"
            hint: "Comma-separated tags. Only projects with ALL tags are shown (leave empty for none)"
            value: m.tags
            buttons: ["Apply", "Cancel"]
            domain: "generic"
        }
    else if index = 3 then
        m.top.advancedRequested = true
    end if
end sub

sub cycleSort()
    if m.sortMode = "newest" then
        m.sortMode = "likes"
    else if m.sortMode = "likes" then
        if m.query <> "" then
            m.sortMode = "relevance"
        else
            m.sortMode = "newest"
        end if
    else
        m.sortMode = "newest"
    end if
    loadPage(true)
end sub

sub onPrompt(evt as object)
    r = evt.GetData()
    if type(r) <> "roAssociativeArray" then return
    tag = SeStr(r.tag, "")
    if SeInt(r.button, -1) = 0 then
        text = SeTrim(SeStr(r.text, ""))
        if tag = "query" then
            m.query = text
            if m.query <> "" then
                m.sortMode = "relevance"
            else if m.sortMode = "relevance" then
                m.sortMode = "newest"
            end if
            loadPage(true)
            return
        else if tag = "tags" then
            m.tags = normalizeTags(text)
            loadPage(true)
            return
        end if
    end if
    focusDefault()
end sub

function normalizeTags(text as string) as string
    out = ""
    parts = text.Split(",")
    for each part in parts
        t = SeTrim(part)
        if t <> "" then
            if out <> "" then out = out + ","
            out = out + t
        end if
    end for
    return out
end function

sub updateInfo()
    label = "Newest"
    if m.sortMode = "likes" then
        label = "Most liked"
    else if m.sortMode = "relevance" then
        label = "Best match"
    end if
    text = "Sorted by: " + label
    if m.query <> "" then text = text + "     Search: " + chr(34) + SeTruncate(m.query, 40) + chr(34)
    if m.tags <> "" then text = text + "     Tags: " + SeTruncate(m.tags, 40)
    if m.items.Count() > 0 then
        text = text + "     " + m.items.Count().ToStr() + " project"
        if m.items.Count() <> 1 then text = text + "s"
        if m.hasMore then text = text + "+"
    end if
    if m.query <> "" or m.tags <> "" then text = text + "     (Back clears filters)"
    m.info.text = text
end sub

' Data loading
' ------------------------
sub loadPage(reset as boolean)
    api = SeNormalizeApi(m.top.apiBase)

    if reset then
        m.reqSeq = m.reqSeq + 1
        m.page = 0
        m.hasMore = false
        m.items = []
        m.errorText = ""
        m.grid.content = CreateObject("roSGNode", "ContentNode")
        m.status.text = "Loading projects..."
        m.status.visible = true
        m.grid.visible = false
        m.loading = false
    else
        if m.loading or not m.hasMore then return
    end if

    m.loading = true
    page = m.page + 1
    url = api + "/projects?p=" + page.ToStr() + "&ps=" + m.pageSize.ToStr()
    if m.sortMode = "newest" then
        url = url + "&sort=newest"
    else if m.sortMode = "likes" then
        url = url + "&sort=likes"
    end if
    if m.query <> "" then url = url + "&q=" + SeUrlEncode(m.query)
    if m.tags <> "" then url = url + "&tags=" + SeUrlEncode(m.tags)

    m.activeTag = "projects:" + m.reqSeq.ToStr() + ":" + page.ToStr()
    apiGet(url, m.activeTag)
    updateInfo()
end sub

sub apiGet(url as string, tag as string)
    ' Drop finished tasks, keep the in-flight one referenced.
    for each key in m.tasks.Keys()
        if m.tasks[key].state = "done" or m.tasks[key].state = "stop" then m.tasks.Delete(key)
    end for

    task = CreateObject("roSGNode", "ApiTask")
    task.url = url
    task.tag = tag
    task.observeField("result", "onApiResult")
    m.tasks[tag] = task
    task.control = "RUN"
end sub

sub onApiResult(evt as object)
    r = evt.GetData()
    if type(r) <> "roAssociativeArray" then return
    if SeStr(r.tag, "") <> m.activeTag then return ' stale response

    m.loading = false
    isFirst = (m.page = 0)

    if not SeBool(r.ok, false) then
        if isFirst then
            m.errorText = SeStr(r.error, "Network error")
            m.status.text = "Could not load projects." + chr(10) + SeTruncate(m.errorText, 120) + chr(10) + "Press * (Options) to retry."
            m.status.visible = true
            m.grid.visible = false
            m.loaded = false
            if m.top.active then m.toolbar.setFocus(true)
        end if
        updateInfo()
        return
    end if

    data = r.data
    if type(data) <> "roArray" then
        data = []
    end if

    m.page = m.page + 1
    m.loaded = true
    m.hasMore = (data.Count() >= m.pageSize)

    nodes = []
    for each p in data
        if type(p) = "roAssociativeArray" then
            id = SeIdStr(p.id)
            if id <> "" then
                node = CreateObject("roSGNode", "ContentNode")
                node.title = SeStr(p.name, "Untitled")
                node.hdPosterUrl = SeThumbnailUrl(SeNormalizeApi(m.top.apiBase), id)
                nodes.Push(node)
                m.items.Push({ id: id, name: SeStr(p.name, "Untitled"), description: SeStr(p.description, "") })
            end if
        end if
    end for

    if isFirst then
        root = CreateObject("roSGNode", "ContentNode")
        root.appendChildren(nodes)
        m.grid.content = root
        if nodes.Count() = 0 then
            m.status.text = "No projects found."
            m.status.visible = true
            m.grid.visible = false
        else
            m.status.visible = false
            m.grid.visible = true
        end if
        if m.top.active and not m.prompt.busy then focusDefault()
    else if nodes.Count() > 0 then
        m.grid.content.appendChildren(nodes)
    end if

    updateInfo()
end sub

' Grid
' ------------------------
sub onGridFocused(evt as object)
    index = SeInt(evt.GetData(), 0)
    m.lastIndex = index
    ' Prefetch the next page two rows before the end.
    if m.hasMore and not m.loading and index >= m.items.Count() - 12 then loadPage(false)
end sub

sub onGridSelected(evt as object)
    index = SeInt(evt.GetData(), -1)
    if index < 0 or index >= m.items.Count() then return
    m.top.projectSelected = m.items[index]
end sub
