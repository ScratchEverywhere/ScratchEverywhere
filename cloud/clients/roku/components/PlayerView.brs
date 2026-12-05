sub init()
    m.designW = 1280
    m.designH = 720

    m.stageW = 480
    m.stageH = 360
    m.assets = {}
    m.currentScene = invalid

    m.penOps = []
    m.penNodes = []
    m.sceneDirty = false
    m.penDirty = false

    m.preActive = []
    m.postActive = []
    m.prePool = { img: [], rect: [], text: [] }
    m.postPool = { img: [], rect: [], text: [] }

    m.inputKeys = {}
    m.inputSeq = 0

    m.outQueue = []
    m.outBatch = []
    m.outSeq = 0

    m.askQueue = []
    m.askId = 0
    m.askActive = false

    m.rxCount = 0
    m.sceneCount = 0
    m.skippedScenes = 0
    m.assetCount = 0
    m.lastSeq = 0

    m.menuOpen = false
    m.noticeTicks = 0
    m.connectionState = "idle"
    m.statusText = ""
    m.closing = false
    m.running = false
    m.loading = false
    m.firstSceneAt = 0
    m.sessionTitle = ""
    m.taskSeq = 0
    m.task = invalid
    m.retired = []

    m.clock = CreateObject("roTimespan")
    m.clock.Mark()

    m.settings = {
        volume: SeRegRead("volume", "80")
        muted: SeRegRead("muted", "0")
    }
    m.clientId = SeClientId()

    m.loadGroup = m.top.findNode("loadGroup")
    m.loadTitle = m.top.findNode("loadTitle")
    m.loadStatus = m.top.findNode("loadStatus")
    m.loadLogo = m.top.findNode("loadLogo")
    m.spinAnim = m.top.findNode("spinAnim")
    m.prompt = m.top.findNode("prompt")
    m.prompt.observeField("result", "onPrompt")

    m.loadLogo.uri = "pkg:/images/header_logo.png"
    m.loadLogo.observeField("loadStatus", "onLogoStatus")

    buildUi()
    layoutStage()
    startHouseTimer()

    m.top.visible = false
end sub

sub onActive()
    if m.top.active then
        m.top.visible = true
        m.top.setFocus(true)
    else
        m.top.visible = false
        if m.running then endSession(false)
    end if
end sub

sub onLogoStatus(evt as object)
    if evt.GetData() <> "ready" then return
    ' Keep the logo's native look but never larger than 420x72.
    bw = m.loadLogo.bitmapWidth
    bh = m.loadLogo.bitmapHeight
    if bw <= 0 or bh <= 0 then return
    s = 1.0
    if 420.0 / bw < s then s = 420.0 / bw
    if 72.0 / bh < s then s = 72.0 / bh
    w = bw * s
    h = bh * s
    m.loadLogo.width = w
    m.loadLogo.height = h
    m.loadLogo.translation = [64, 24 + ((72 - h) / 2)]
end sub

' UI
' ------------------------
sub buildUi()
    m.root = m.top.findNode("uiRoot")

    ' Stage: background, items before the pen marker, pen layer, items after.
    m.stageRoot = CreateObject("roSGNode", "Group")
    m.stageRoot.id = "stageRoot"

    m.bgRect = CreateObject("roSGNode", "Rectangle")
    m.bgRect.width = m.stageW
    m.bgRect.height = m.stageH
    m.bgRect.color = &hFFFFFFFF
    m.stageRoot.appendChild(m.bgRect)

    m.preRoot = CreateObject("roSGNode", "Group")
    m.preRoot.id = "preRoot"
    m.stageRoot.appendChild(m.preRoot)

    m.penGroup = CreateObject("roSGNode", "Group")
    m.penGroup.id = "penGroup"
    m.stageRoot.appendChild(m.penGroup)

    m.postRoot = CreateObject("roSGNode", "Group")
    m.postRoot.id = "postRoot"
    m.stageRoot.appendChild(m.postRoot)

    m.root.appendChild(m.stageRoot)

    ' clippingRect on a scaled Group is unreliable, so anything that spills past
    ' the stage (off-screen sprites) is hidden by four solid bars instead.
    ' These bars are also the letter/pillar boxing.
    m.masks = []
    for i = 0 to 3
        bar = CreateObject("roSGNode", "Rectangle")
        bar.color = &h000000FF
        m.root.appendChild(bar)
        m.masks.Push(bar)
    end for

    ' Connection status: only shown when something is wrong (see refreshStatus).
    m.statusLabel = makeLabel("", 24, 12, m.designW - 48, 30, "font:SmallBoldSystemFont", &hFBBF24FF)
    m.statusLabel.horizAlign = "left"
    m.statusLabel.visible = false
    m.root.appendChild(m.statusLabel)

    m.noticeBg = makeRect(0, m.designH - 84, m.designW, 84, &h000000B8, 0)
    m.noticeBg.visible = false
    m.root.appendChild(m.noticeBg)
    m.noticeLabel = makeLabel("", 40, m.designH - 74, m.designW - 80, 64, "font:MediumBoldSystemFont", &hFDE68AFF)
    m.noticeLabel.horizAlign = "center"
    m.noticeLabel.visible = false
    m.root.appendChild(m.noticeLabel)

    buildMenu()
end sub

sub buildMenu()
    m.menuGroup = CreateObject("roSGNode", "Group")
    m.menuGroup.visible = false
    m.root.appendChild(m.menuGroup)

    backdrop = makeRect(0, 0, m.designW, m.designH, &h000000B4, 0)
    m.menuGroup.appendChild(backdrop)

    panel = makeRect(320, 120, 640, 480, &h111827F5, 18)
    m.menuGroup.appendChild(panel)

    title = makeLabel("Paused", 370, 146, 540, 44, "font:LargeBoldSystemFont", &hFFFFFFFF)
    title.horizAlign = "left"
    m.menuGroup.appendChild(title)

    subtitle = makeLabel("Options closes this menu. Back returns to the projects.", 370, 192, 540, 32, "font:SmallSystemFont", &h9CA3AFFF)
    subtitle.horizAlign = "left"
    m.menuGroup.appendChild(subtitle)

    m.menuButtons = CreateObject("roSGNode", "ButtonGroup")
    m.menuButtons.translation = [370, 242]
    m.menuButtons.minWidth = 540
    m.menuButtons.maxWidth = 540
    m.menuButtons.buttonHeight = 50
    m.menuButtons.itemSpacings = [8, 8, 8, 8, 8]
    m.menuButtons.textColor = &hE5E7EBFF
    m.menuButtons.focusedTextColor = &h111827FF
    m.menuButtons.buttons = ["Green Flag", "Stop All", "Resync", "Toggle audio", "Back to projects"]
    m.menuButtons.observeField("buttonSelected", "onMenuButton")
    m.menuGroup.appendChild(m.menuButtons)
end sub

function makeLabel(text as string, x as float, y as float, w as float, h as float, font as string, color as integer) as object
    node = CreateObject("roSGNode", "Label")
    node.text = text
    node.translation = [x, y]
    node.width = w
    node.height = h
    node.font = font
    node.color = color
    node.vertAlign = "center"
    node.horizAlign = "left"
    node.wrap = false
    return node
end function

function makeRect(x as float, y as float, w as float, h as float, color as integer, radius as float) as object
    node = CreateObject("roSGNode", "Rectangle")
    node.translation = [x, y]
    node.width = w
    node.height = h
    node.color = color
    if radius > 0 then
        effect = makeEffect(radius)
        if effect <> invalid then node.effect = effect
    end if
    return node
end function

function makeEffect(radius as float) as object
    effect = CreateObject("roSGNode", "Effect")
    if effect = invalid then return invalid
    if effect.supported = false then return invalid
    effect.borderRadius = [radius * 1.0]
    return effect
end function


' Layout
' ------------------------
sub layoutStage()
    ' Full screen: scale the stage as large as fits, letter/pillar boxing the
    ' rest with the black mask bars.
    availW = m.designW
    availH = m.designH
    if m.stageW < 1 then m.stageW = 1
    if m.stageH < 1 then m.stageH = 1

    scale = availW / m.stageW
    vertical = availH / m.stageH
    if vertical < scale then scale = vertical
    if scale <= 0 then scale = 1

    shownW = m.stageW * scale
    shownH = m.stageH * scale
    offX = (m.designW - shownW) / 2
    offY = (m.designH - shownH) / 2

    m.stageRoot.translation = [offX, offY]
    m.stageRoot.scale = [scale, scale]
    m.stageRoot.scaleRotateCenter = [0, 0]
    maskSet(m.masks[0], 0, 0, m.designW, offY)
    maskSet(m.masks[1], 0, offY + shownH, m.designW, m.designH - (offY + shownH))
    maskSet(m.masks[2], 0, offY, offX, shownH)
    maskSet(m.masks[3], offX + shownW, offY, m.designW - (offX + shownW), shownH)

    m.bgRect.width = m.stageW
    m.bgRect.height = m.stageH
end sub

sub maskSet(bar as object, x as float, y as float, w as float, h as float)
    if w < 0 then w = 0
    if h < 0 then h = 0
    bar.translation = [x, y]
    bar.width = w
    bar.height = h
end sub


' Scene messages
' ------------------------
sub handleServerMessage(msg as object)
    kind = SeStr(msg.type, "")
    m.rxCount = m.rxCount + 1
    if m.rxCount <= 15 and kind <> "asset" then print "[SE! Cloud] scene got: "; kind
    if kind = "ready" then
        applyReady(msg)
    else if kind = "asset" then
        applyAsset(msg)
    else if kind = "scene" then
        applyScene(msg)
    else if kind = "pen" then
        applyPen(msg)
    else if kind = "ask" then
        showAsk(msg)
    else if kind = "clipboard" then
        showNotice("Clipboard: " + SeTruncate(SeStr(msg.text, ""), 120))
    else if kind = "error" then
        reportProblem("Error: " + SeTruncate(SeStr(msg.message, "runtime error"), 150))
    else if kind = "exit" then
        reportProblem("Session ended: " + SeTruncate(SeStr(msg.reason, "exit"), 150))
    else if kind = "session" then
        state = SeStr(msg.state, "")
        if state = "error" then
            reportProblem("Session error: " + SeTruncate(SeStr(msg.error, "unknown"), 150))
        end if
    end if
end sub

sub applyReady(msg as object)
    w = SeInt(msg.width, 0)
    h = SeInt(msg.height, 0)
    if w > 0 and h > 0 then
        if w <> m.stageW or h <> m.stageH then
            m.stageW = w
            m.stageH = h
            layoutStage()
        end if
    end if
    if m.loading and m.sceneCount = 0 then setLoadStatus("Starting project...", false)
end sub

sub applyAsset(msg as object)
    id = SeStr(msg.id, "")
    url = SeStr(msg.url, "")
    if id = "" or url = "" then return

    m.assets[id] = SeAssetUrl(m.assetBase, url, m.token)
    if m.assetLogs = invalid then m.assetLogs = 0
    if m.assetLogs < 3 then
        m.assetLogs = m.assetLogs + 1
        print "[SE! Cloud] asset "; id; " -> "; m.assets[id]
    end if

    ' A late texture can complete a scene or a pen stamp that was already shown.
    ' Coalesce these repairs on the house timer instead of rebuilding once per
    ' asset in a resync burst.  Sound assets are streamed separately.
    if SeStr(msg.kind, "texture") <> "sound" then
        if m.currentScene <> invalid then m.sceneDirty = true
        if penUsesAsset(id) then m.penDirty = true
    end if
end sub


sub noteAsset()
    m.assetCount = m.assetCount + 1
    if m.loading and m.sceneCount = 0 then setLoadStatus("Loading assets (" + m.assetCount.ToStr() + ")...", false)
end sub


sub applyScene(msg as object)
    w = SeInt(msg.w, 0)
    h = SeInt(msg.h, 0)
    if w > 0 and h > 0 then
        if w <> m.stageW or h <> m.stageH then
            m.stageW = w
            m.stageH = h
            layoutStage()
        end if
    end if
    m.currentScene = msg
    m.sceneDirty = false
    m.sceneCount = m.sceneCount + 1
    m.lastSeq = SeInt(msg.seq, 0)
    renderScene(msg)

    if m.sceneCount = 1 then
        m.firstSceneAt = m.clock.TotalMilliseconds()
        if m.loading then setLoadStatus("Loading graphics...", false)
    end if
end sub


sub renderScene(msg as object)
    if m.stageRoot = invalid then return

    bg = msg.bg
    if type(bg) = "roArray" then
        m.bgRect.color = SeColor(bg)
    else
        m.bgRect.color = &hFFFFFFFF
    end if

    items = msg.items
    if type(items) <> "roArray" then items = []

    preItems = []
    postItems = []
    sawPen = false
    for each item in items
        t = SeStr(item.t, "")
        if t = "pen" then
            sawPen = true
        else if sawPen then
            postItems.Push(item)
        else
            preItems.Push(item)
        end if
    end for

    renderItemList(m.preRoot, preItems, true)
    renderItemList(m.postRoot, postItems, false)
    if m.sceneLogs = invalid then m.sceneLogs = 0
    if m.sceneLogs < 2 then
        nImg = 0
        nRect = 0
        nText = 0
        for each it in items
            tt = SeStr(it.t, "")
            if tt = "img" then nImg = nImg + 1
            if tt = "rect" then nRect = nRect + 1
            if tt = "text" then nText = nText + 1
        end for
        print "[SE! Cloud] items img="; nImg; " rect="; nRect; " text="; nText; " preChildren="; m.preRoot.GetChildCount(); " postChildren="; m.postRoot.GetChildCount()
        shown = 0
        for each it in items
            if shown < 6 then
                print "[SE! Cloud] item: "; Left(FormatJson(it), 300)
                shown = shown + 1
            end if
        end for
    end if
    if m.sceneLogs < 5 then
        m.sceneLogs = m.sceneLogs + 1
        print "[SE! Cloud] scene rendered: pre="; preItems.Count(); " post="; postItems.Count(); " assets="; m.assets.Count(); " stage="; m.stageW; "x"; m.stageH
    end if
end sub

sub renderItemList(root as object, items as object, isPre as boolean)
    pool = m.postPool
    active = m.postActive
    if isPre then
        pool = m.prePool
        active = m.preActive
    end if

    newActive = []
    reorder = false
    slot = 0

    for each item in items
        kind = SeStr(item.t, "")
        if kind = "img" or kind = "rect" or kind = "text" then
            state = invalid
            if slot < active.Count() then
                if active[slot].kind = kind then
                    state = active[slot]
                    active[slot] = invalid
                end if
            end if
            if state = invalid then
                state = takePooled(pool, kind)
                reorder = true
            end if
            applyItem(state, item)
            newActive.Push(state)
            slot = slot + 1
        end if
    end for

    ' Any unused node that is not at the tail forces a re-order.
    for i = 0 to active.Count() - 1
        if active[i] <> invalid and i < newActive.Count() then reorder = true
    end for

    while root.GetChildCount() > newActive.Count()
        root.RemoveChildIndex(root.GetChildCount() - 1)
    end while

    if reorder then
        root.RemoveChildrenIndex(root.GetChildCount(), 0)
        nodes = []
        for each state in newActive
            nodes.Push(state.node)
        end for
        root.AppendChildren(nodes)
    end if

    for i = 0 to active.Count() - 1
        if active[i] <> invalid then releasePooled(pool, active[i])
    end for

    if isPre then
        m.preActive = newActive
    else
        m.postActive = newActive
    end if
end sub

function takePooled(pool as object, kind as string) as object
    list = pool[kind]
    if list = invalid then
        list = []
        pool[kind] = list
    end if
    if list.Count() > 0 then
        state = list[list.Count() - 1]
        list.Delete(list.Count() - 1)
        return state
    end if
    return makeItemNode(kind)
end function

sub releasePooled(pool as object, state as object)
    list = pool[state.kind]
    if list = invalid then
        list = []
        pool[state.kind] = list
    end if
    if list.Count() < 32 then list.Push(state)
end sub

function makeItemNode(kind as string) as object
    state = {
        kind: kind
        node: invalid
        poster: invalid
        effect: invalid
        effectTried: false
        uri: ""
    }

    if kind = "img" then
        wrapper = CreateObject("roSGNode", "Group")
        poster = CreateObject("roSGNode", "Poster")
        poster.observeField("loadStatus", "onPosterStatus")
        wrapper.appendChild(poster)
        state.node = wrapper
        state.poster = poster
    else if kind = "rect" then
        state.node = CreateObject("roSGNode", "Rectangle")
    else
        state.node = CreateObject("roSGNode", "Label")
    end if

    return state
end function

sub applyItem(state as object, item as object)
    if state.kind = "img" then
        applyImage(state, item)
    else if state.kind = "rect" then
        applyRect(state, item)
    else
        applyText(state, item)
    end if
end sub

sub applyImage(state as object, item as object)
    w = SeNum(item.w, 1)
    h = SeNum(item.h, 1)
    if w <= 0 then w = 1
    if h <= 0 then h = 1

    x = SeNum(item.x, 0)
    y = SeNum(item.y, 0)
    centered = true
    if item.centered = false then centered = false

    cx = x
    cy = y
    if not centered then
        cx = x + (w / 2)
        cy = y + (h / 2)
    end if

    ' A uv sub-rect is rendered by drawing the whole texture at the size the
    ' sub-rect would have if it filled the destination, then clipping the
    ' wrapper to the destination.  SceneGraph Posters have no source-rect
    ' field, but clippingRect gives the same result without extra downloads.
    u0 = 0.0
    v0 = 0.0
    u1 = 1.0
    v1 = 1.0
    cropped = false
    uv = item.uv
    if type(uv) = "roArray" and uv.Count() >= 4 then
        u0 = SeClamp(SeNum(uv[0], 0), 0, 1)
        v0 = SeClamp(SeNum(uv[1], 0), 0, 1)
        u1 = SeClamp(SeNum(uv[2], 1), 0, 1)
        v1 = SeClamp(SeNum(uv[3], 1), 0, 1)
        if u1 - u0 > 0.0001 and v1 - v0 > 0.0001 then
            if u0 > 0.0001 or v0 > 0.0001 or u1 < 0.9999 or v1 < 0.9999 then
                cropped = true
            end if
        end if
    end if

    fullW = w
    fullH = h
    if cropped then
        fullW = w / (u1 - u0)
        fullH = h / (v1 - v0)
        ' Guard against an absurd scale from a degenerate uv rect.
        if fullW > 8192 or fullH > 8192 then
            cropped = false
            u0 = 0.0
            v0 = 0.0
            u1 = 1.0
            v1 = 1.0
            fullW = w
            fullH = h
        end if
    end if

    wrapper = state.node
    wrapper.translation = [cx, cy]
    wrapper.rotation = SeRotation(SeNum(item.rot, 0))
    if cropped then
        wrapper.clippingRect = [-(w / 2), -(h / 2), w, h]
        state.cropped = true
    else if state.cropped = true then
        wrapper.clippingRect = [0, 0, 0, 0]
        state.cropped = false
    end if

    opacity = SeNum(item.opacity, 1)
    if opacity < 0 then opacity = 0
    if opacity > 1 then opacity = 1
    wrapper.opacity = opacity
    wrapper.visible = (opacity > 0)

    poster = state.poster
    poster.width = fullW
    poster.height = fullH
    poster.scaleRotateCenter = [fullW / 2, fullH / 2]
    if cropped then
        if item.flip = true then
            poster.translation = [-(w / 2) - fullW + (u1 * fullW), -(h / 2) - (v0 * fullH)]
            poster.scale = [-1, 1]
        else
            poster.translation = [-(w / 2) - (u0 * fullW), -(h / 2) - (v0 * fullH)]
            poster.scale = [1, 1]
        end if
    else
        poster.translation = [-(w / 2), -(h / 2)]
        if item.flip = true then
            poster.scale = [-1, 1]
        else
            poster.scale = [1, 1]
        end if
    end if

    ' Positive brightness cannot be reproduced with blendColor; negative
    ' brightness and the Scratch colour effect are approximated/ignored.
    bright = SeNum(item.bright, 0)
    if bright < 0 then
        factor = 1 + (bright / 100)
        if factor < 0 then factor = 0
        shade = Int(255 * factor)
        poster.blendColor = (shade << 24) or (shade << 16) or (shade << 8) or 255
    else
        poster.blendColor = &hFFFFFFFF
    end if

    url = assetUrl(SeStr(item.id, ""))
    if url <> "" then
        if state.uri <> url then
            poster.uri = url
            state.uri = url
        end if
    else if state.uri <> "" then
        poster.uri = ""
        state.uri = ""
    end if
end sub

sub applyRect(state as object, item as object)
    node = state.node
    x = SeNum(item.x, 0)
    y = SeNum(item.y, 0)
    w = SeNum(item.w, 1)
    h = SeNum(item.h, 1)
    if w <= 0 then w = 1
    if h <= 0 then h = 1

    node.translation = [x, y]
    node.width = w
    node.height = h
    node.color = SeColor(item.color)
    node.rotation = 0
    node.opacity = 1
    node.visible = true

    radius = SeNum(item.radius, 0)
    if radius > 0 then
        ' Do not allocate a fresh Effect every frame on platforms where the
        ' node exists but is unsupported.
        if state.effect = invalid and not state.effectTried then
            state.effect = makeEffect(radius)
            state.effectTried = true
        end if
        if state.effect <> invalid then
            state.effect.borderRadius = [radius * 1.0]
            node.effect = state.effect
        end if
    else
        state.effect = invalid
        state.effectTried = false
        node.effect = invalid
    end if
end sub

sub applyText(state as object, item as object)
    node = state.node
    text = SeStr(item.text, "")
    size = SeInt(item.size, 16)
    if size < 1 then size = 1

    w = SeNum(item.w, 0)
    x = SeNum(item.x, 0)
    y = SeNum(item.y, 0)
    centered = (SeStr(item.align, "left") = "center")

    node.text = text
    node.color = SeColor(item.color)
    node.font = SeFontForSize(size)
    node.vertAlign = "top"
    node.rotation = 0
    node.opacity = 1
    node.visible = true
    node.height = 0

    ' Roku fonts are wider than the project's, so give the block some slack
    ' instead of letting the Label ellipsize.  x/y is the top-left of the
    ' measured block; "center" centres the text inside that block.
    pad = 40
    multi = (Instr(1, text, Chr(10)) > 0)
    if centered then
        if w <= 0 then w = 1
        node.translation = [x - pad, y]
        node.width = w + (pad * 2)
        node.wrap = multi
        node.horizAlign = "center"
    else
        node.translation = [x, y]
        node.horizAlign = "left"
        if multi then
            if w <= 0 then w = m.stageW
            node.width = w + pad
            node.wrap = true
        else
            node.width = 0
            node.wrap = false
        end if
    end if
end sub

function assetUrl(id as string) as string
    if id = "" then return ""
    if m.assets.DoesExist(id) then return m.assets[id]
    return ""
end function

' Pen layer
' ------------------------
sub applyPen(msg as object)
    if msg.reset = true then clearPen()
    ops = msg.ops
    if type(ops) = "roArray" then
        for each op in ops
            addPenOp(op)
        end for
    end if
end sub

sub clearPen()
    if m.penGroup <> invalid then m.penGroup.RemoveChildrenIndex(m.penGroup.GetChildCount(), 0)
    m.penNodes = []
    m.penOps = []
    m.penDirty = false
end sub

sub rebuildPen()
    oldOps = m.penOps
    clearPen()
    for each op in oldOps
        addPenOp(op)
    end for
end sub

sub addPenOp(op as object)
    node = makePenNode(op)
    if node = invalid then return

    m.penOps.Push(op)
    m.penNodes.Push(node)
    m.penGroup.appendChild(node)

    while m.penOps.Count() > 400
        m.penOps.Delete(0)
        m.penNodes.Delete(0)
        m.penGroup.RemoveChildIndex(0)
    end while
end sub

function makePenNode(op as object) as object
    kind = SeStr(op.k, "")
    if kind = "line" then return makePenLine(op)
    if kind = "dot" then return makePenDot(op)
    if kind = "stamp" then return makePenStamp(op)
    return invalid
end function

function makePenLine(op as object) as object
    x1 = SeNum(op.x1, 0)
    y1 = SeNum(op.y1, 0)
    x2 = SeNum(op.x2, 0)
    y2 = SeNum(op.y2, 0)
    size = SeNum(op.size, 2)
    if size <= 0 then size = 1

    dx = x2 - x1
    dy = y2 - y1
    length = Sqr((dx * dx) + (dy * dy))
    if length < 0.01 then return makePenDot({ x: x1, y: y1, size: size, color: op.color })

    node = CreateObject("roSGNode", "Rectangle")
    node.width = length + size
    node.height = size
    node.translation = [((x1 + x2) / 2) - ((length + size) / 2), ((y1 + y2) / 2) - (size / 2)]
    node.scaleRotateCenter = [(length + size) / 2, size / 2]
    node.rotation = seAngle(dx, dy)
    node.color = SeColor(op.color)
    node.blendingEnabled = true

    effect = makeEffect(size / 2)
    if effect <> invalid then node.effect = effect
    return node
end function

function makePenDot(op as object) as object
    x = SeNum(op.x, 0)
    y = SeNum(op.y, 0)
    size = SeNum(op.size, 2)
    if size <= 0 then size = 1

    node = CreateObject("roSGNode", "Rectangle")
    node.width = size
    node.height = size
    node.translation = [x - (size / 2), y - (size / 2)]
    node.color = SeColor(op.color)
    node.blendingEnabled = true

    effect = makeEffect(size / 2)
    if effect <> invalid then node.effect = effect
    return node
end function

function makePenStamp(op as object) as object
    w = SeNum(op.w, 1)
    h = SeNum(op.h, 1)
    if w <= 0 then w = 1
    if h <= 0 then h = 1

    wrapper = CreateObject("roSGNode", "Group")
    wrapper.translation = [SeNum(op.x, 0), SeNum(op.y, 0)]
    wrapper.rotation = SeRotation(SeNum(op.rot, 0))

    opacity = SeNum(op.opacity, 1)
    if opacity < 0 then opacity = 0
    if opacity > 1 then opacity = 1
    wrapper.opacity = opacity

    poster = CreateObject("roSGNode", "Poster")
    poster.width = w
    poster.height = h
    poster.translation = [-(w / 2), -(h / 2)]
    poster.scaleRotateCenter = [w / 2, h / 2]
    if op.flip = true then
        poster.scale = [-1, 1]
    else
        poster.scale = [1, 1]
    end if

    bright = SeNum(op.bright, 0)
    if bright < 0 then
        factor = 1 + (bright / 100)
        if factor < 0 then factor = 0
        shade = Int(255 * factor)
        poster.blendColor = (shade << 24) or (shade << 16) or (shade << 8) or 255
    else
        poster.blendColor = &hFFFFFFFF
    end if

    url = assetUrl(SeStr(op.id, ""))
    if url <> "" then poster.uri = url

    wrapper.appendChild(poster)
    return wrapper
end function

function penUsesAsset(id as string) as boolean
    for each op in m.penOps
        if SeStr(op.k, "") = "stamp" and SeStr(op.id, "") = id then return true
    end for
    return false
end function

function seAngle(dx as float, dy as float) as float
    ' Returns a SceneGraph rotation (radians, positive counter-clockwise)
    ' that aligns a horizontal rectangle with the screen-space vector.
    if Abs(dx) < 0.0001 then
        if dy >= 0 then return -1.5707963267948966
        return 1.5707963267948966
    end if
    angle = Atn(dy / dx)
    if dx < 0 then angle = angle + 3.141592653589793
    return -angle
end function


' Session / task wiring
' ------------------------
sub onSessionRequest(evt as object)
    s = evt.GetData()
    if type(s) <> "roAssociativeArray" then return
    startSessionNow(s)
end sub

sub startSessionNow(s as object)
    project = SeTrim(SeStr(s.project, ""))
    if project = "" then
        m.closing = false
        m.running = true
        showLoading("SE! Cloud")
        setLoadStatus("Project URL is required." + chr(10) + "Press Back to return.", true)
        return
    end if

    retireTask()
    closeMenu()

    m.closing = false
    m.running = true
    m.assetBase = SeNormalizeGateway(SeStr(s.gateway, ""))
    m.token = SeTrim(SeStr(s.token, ""))
    m.assets = {}
    m.askQueue = []
    m.askActive = false
    m.askId = 0
    m.rxCount = 0
    m.sceneCount = 0
    m.skippedScenes = 0
    m.assetCount = 0
    m.sceneLogs = 0
    m.statLogs = 0
    m.stageW = 480
    m.stageH = 360
    layoutStage()
    stopAudio()
    clearStage()

    m.outQueue = []
    m.outBatch = []
    m.outSeq = 0
    m.inputKeys = {}
    m.inputSeq = 0

    m.noticeTicks = 0
    m.noticeLabel.visible = false
    m.noticeBg.visible = false

    m.sessionTitle = SeStr(s.title, "")
    showLoading(m.sessionTitle)
    setLoadStatus("Creating session...", false)

    m.taskSeq = m.taskSeq + 1
    task = CreateObject("roSGNode", "CloudTask")
    task.id = "cloudTask" + m.taskSeq.ToStr()
    task.observeField("inboxSeq", "onInbox")
    task.observeField("connectionState", "onConnectionState")
    task.observeField("connectionStatus", "onConnectionStatus")
    task.observeField("outboxAck", "onOutboxAck")
    task.observeField("wsOpen", "onWsOpen")
    task.observeField("state", "onTaskState")
    task.observeField("audioPath", "onAudioPath")
    m.root.appendChild(task)
    m.task = task

    task.gatewayUrl = m.assetBase
    task.token = m.token
    task.projectUrl = project
    task.clientId = m.clientId
    task.restart = SeBool(s.restart, false)
    volume = Int(Val(m.settings.volume))
    if volume < 0 or volume > 100 or m.settings.volume = "" then volume = 80
    task.volume = volume
    task.muted = (m.settings.muted = "1")
    task.audioEnabled = true

    m.connectionState = "idle"
    m.statusText = ""
    task.control = "RUN"
end sub

' Stops the current task and parks it until it reports "done" so its socket
' can close cleanly before the node is dropped.
sub retireTask()
    if m.task = invalid then return
    t = m.task
    m.task = invalid
    for each f in ["inboxSeq", "connectionState", "connectionStatus", "outboxAck", "wsOpen", "audioPath"]
        t.unobserveField(f)
    end for
    if t.state = "run" then
        t.command = "stop"
        m.retired.Push(t.id)
    else
        m.root.removeChild(t)
    end if
end sub

sub onTaskState(evt as object)
    if evt.GetData() <> "done" then return
    node = evt.GetRoSGNode()
    if node = invalid then return
    for i = 0 to m.retired.Count() - 1
        if m.retired[i] = node.id then
            m.retired.Delete(i)
            m.root.removeChild(node)
            return
        end if
    end for
end sub

' Ends the current session.  Used by Back, the menu's "Back to projects" and
' when the router switches away from this view.
sub endSession(notify as boolean)
    if m.closing and not m.running then return
    m.closing = true
    m.running = false
    m.loading = false
    m.inputKeys = {}
    m.askActive = false
    m.askId = 0
    m.askQueue = []
    if m.prompt.busy then m.prompt.dismiss = true
    closeMenu()
    stopAudio()
    retireTask()
    clearStage()
    hideLoading()
    m.statusLabel.visible = false
    m.noticeLabel.visible = false
    m.noticeBg.visible = false
    if notify then m.top.finished = true
end sub

sub exitSession()
    endSession(true)
end sub

' Batches arrive from the task thread.  Frame skipping: a scene message is a
' complete replacement, so if a batch carries several only the newest is
' rendered.  (The task also drops superseded scenes before they are even
' parsed; see CloudTask.)  Assets and pen operations are never skipped.
sub onInbox(evt as object)
    if m.task = invalid then return
    seq = m.task.inboxSeq
    batch = m.task.inbox
    if type(batch) = "roArray" then
        lastScene = -1
        for i = 0 to batch.Count() - 1
            if type(batch[i]) = "roAssociativeArray" then
                if SeStr(batch[i].type, "") = "scene" then lastScene = i
            end if
        end for
        for i = 0 to batch.Count() - 1
            msg = batch[i]
            if type(msg) = "roAssociativeArray" then
                kind = SeStr(msg.type, "")
                if kind = "scene" and i < lastScene then
                    m.skippedScenes = m.skippedScenes + 1
                else if kind = "asset" then
                    handleServerMessage(msg)
                    noteAsset()
                else
                    handleServerMessage(msg)
                end if
            end if
        end for
    end if
    if m.task <> invalid then m.task.ack = seq
end sub

sub onConnectionState(evt as object)
    state = SeStr(evt.GetData(), "idle")
    m.connectionState = state

    text = state
    isError = false
    if state = "connected" then
        text = "Connected"
    else if state = "creating" then
        text = "Creating session..."
    else if state = "connecting" then
        text = "Connecting to gateway..."
    else if state = "reconnecting" then
        text = "Reconnecting..."
        if m.task <> invalid then
            detail = SeStr(m.task.connectionStatus, "")
            if detail <> "" then text = "Reconnecting: " + SeTruncate(detail, 100)
        end if
    else if state = "error" or state = "exited" then
        isError = true
        if m.task <> invalid then text = SeStr(m.task.connectionStatus, state)
    else if state = "done" then
        text = ""
    end if

    m.statusText = text
    if m.loading then
        if state = "connected" then
            if m.sceneCount = 0 then setLoadStatus("Starting project...", false)
        else if state = "done" then
            ' keep whatever the loading screen already says
        else if isError then
            setLoadStatus(text + chr(10) + "Press Back to return to the projects.", true)
        else
            setLoadStatus(text, false)
        end if
    else if isError then
        showNotice(SeTruncate(text, 160))
    end if
    refreshStatus()
end sub

sub onConnectionStatus(evt as object)
    text = SeStr(evt.GetData(), "")
    if text = "" then return
    if m.connectionState = "connected" then return
    m.statusText = SeTruncate(text, 120)
    if m.loading and m.connectionState <> "error" and m.connectionState <> "exited" then
        setLoadStatus(m.statusText, false)
    end if
    refreshStatus()
end sub

sub onWsOpen(evt as object)
    if evt.GetData() = true then sendInput()
end sub

sub onOutboxAck(evt as object)
    flushOutbox()
end sub

' The small top-left status line only appears when the stream is unhealthy
' and the loading screen is not up.
sub refreshStatus()
    if m.statusLabel = invalid then return
    show = false
    if not m.loading and m.running then
        s = m.connectionState
        if s = "reconnecting" or s = "creating" or s = "connecting" or s = "error" or s = "exited" then show = (m.statusText <> "")
    end if
    m.statusLabel.text = m.statusText
    if m.connectionState = "error" or m.connectionState = "exited" then
        m.statusLabel.color = &hF87171FF
    else
        m.statusLabel.color = &hFBBF24FF
    end if
    m.statusLabel.visible = show
end sub

sub showNotice(text as string)
    if m.noticeLabel = invalid then return
    m.noticeLabel.text = SeTruncate(text, 150)
    show = (m.noticeLabel.text <> "")
    m.noticeLabel.visible = show
    m.noticeBg.visible = show
    m.noticeTicks = 70
end sub

' Server-reported problems: shown on the loading screen if the project never
' got going, as a notice otherwise.
sub reportProblem(text as string)
    if m.loading then
        setLoadStatus(text + chr(10) + "Press Back to return to the projects.", true)
    else
        showNotice(text)
    end if
end sub

' Loading screen
' ------------------------
sub showLoading(title as string)
    m.loading = true
    if title = "" then title = "Loading"
    m.loadTitle.text = SeTruncate(title, 60)
    m.loadStatus.text = ""
    m.loadStatus.color = &hAAAAAAFF
    m.loadGroup.visible = true
    m.spinAnim.control = "start"
    refreshStatus()
end sub

sub hideLoading()
    m.loading = false
    m.loadGroup.visible = false
    m.spinAnim.control = "stop"
    refreshStatus()
end sub

sub setLoadStatus(text as string, isError as boolean)
    if m.loadStatus = invalid then return
    m.loadStatus.text = text
    if isError then
        m.loadStatus.color = &hF87171FF
        m.spinAnim.control = "stop"
    else
        m.loadStatus.color = &hAAAAAAFF
    end if
end sub

' True once every poster that has a source has finished loading (or failed).
function postersSettled() as boolean
    for each list in [m.preActive, m.postActive]
        for each st in list
            if st <> invalid and st.kind = "img" then
                if st.poster.loadStatus = "loading" then return false
            end if
        end for
    end for
    return true
end function


' Outbox (controls/answers)
' ------------------------
sub sendMessage(msg as object)
    print "[SE! Cloud] queue out: "; FormatJson(msg)
    m.outQueue.Push(msg)
    flushOutbox()
end sub

sub flushOutbox()
    if m.task = invalid then return

    if m.outBatch.Count() > 0 then
        if m.task.outboxAck >= m.outSeq then
            m.outBatch = []
        else
            return
        end if
    end if

    if m.outQueue.Count() = 0 then return

    batch = []
    while m.outQueue.Count() > 0 and batch.Count() < 16
        batch.Push(m.outQueue.Shift())
    end while

    m.outSeq = m.outSeq + 1
    m.outBatch = batch
    m.task.outbox = batch
    m.task.outboxSeq = m.outSeq
end sub

sub sendControl(action as string)
    sendMessage({ "type": "control", "action": action })
end sub

' Input
' ------------------------
sub sendInput()
    if m.task = invalid then return

    keys = []
    for each key in m.inputKeys.Keys()
        keys.Push(key)
    end for

    snapshot = {
        "type": "input"
        "keys": keys
        "buttons": []
        "x": Int(m.stageW / 2)
        "y": Int(m.stageH / 2)
        "down": false
        "button": 0
        "scroll": 0
        "lx": 0
        "ly": 0
        "rx": 0
        "ry": 0
    }

    m.inputSeq = m.inputSeq + 1
    m.task.inputJson = FormatJson(snapshot)
    m.task.inputSeq = m.inputSeq
end sub

sub pressKey(name as string)
    if m.inputKeys.DoesExist(name) then return
    m.inputKeys[name] = true
    sendInput()
end sub

sub releaseKey(name as string)
    if not m.inputKeys.DoesExist(name) then return
    m.inputKeys.Delete(name)
    sendInput()
end sub

sub clearInput()
    if m.inputKeys.Count() = 0 then return
    m.inputKeys = {}
    sendInput()
end sub


' Remote key handling
' ------------------------
function onKeyEvent(key as string, press as boolean) as boolean
    if m.closing or not m.running then return false
    if m.prompt.busy then return false

    ' Back always ends the session (and swallows the release so the channel
    ' itself is not closed).
    if key = "back" then
        if m.menuOpen then
            if press then closeMenu()
        else
            if press then exitSession()
        end if
        return true
    end if

    ' While the loading screen is up the project is not playable yet.
    if m.loading then return true

    if m.menuOpen then
        if key = "options" or key = "info" then
            if press then closeMenu()
            return true
        end if
        return false
    end if

    if key = "options" or key = "info" then
        if press then openMenu()
        return true
    end if

    if key = "OK" or key = "ok" then
        if press then
            pressKey("a")
        else
            releaseKey("a")
        end if
        return true
    end if

    if key = "up" then
        if press then pressKey("up arrow") else releaseKey("up arrow")
        return true
    end if
    if key = "down" then
        if press then pressKey("down arrow") else releaseKey("down arrow")
        return true
    end if
    if key = "left" then
        if press then pressKey("left arrow") else releaseKey("left arrow")
        return true
    end if
    if key = "right" then
        if press then pressKey("right arrow") else releaseKey("right arrow")
        return true
    end if

    if key = "play" then
        if press then pressKey("1") else releaseKey("1")
        return true
    else if key = "rewind" then
        if press then pressKey("y") else releaseKey("y")
        return true
    else if key = "fastforward" then
        if press then pressKey("x") else releaseKey("x")
        return true
    else if key = "replay" then
        if press then pressKey("b") else releaseKey("b")
        return true
    end if

    return false
end function

' Menu
' ------------------------
sub openMenu()
    if m.menuGroup = invalid or m.prompt.busy then return
    ' The menu takes key focus; release anything the project thinks is held.
    clearInput()
    m.menuOpen = true
    m.menuGroup.visible = true
    m.menuButtons.setFocus(true)
end sub

sub closeMenu()
    m.menuOpen = false
    if m.menuGroup <> invalid then m.menuGroup.visible = false
    if m.top.active then m.top.setFocus(true)
end sub

sub onMenuButton(evt as object)
    ' ButtonGroup initialises buttonSelected when the buttons array is set;
    ' ignore any selection event that is not caused by the open menu.
    if not m.menuOpen then return
    index = SeInt(evt.GetData(), -1)
    if index = 0 then
        sendControl("greenflag")
    else if index = 1 then
        sendControl("stopall")
    else if index = 2 then
        sendControl("resync")
    else if index = 3 then
        toggleAudio()
    else if index = 4 then
        closeMenu()
        exitSession()
        return
    end if
    closeMenu()
end sub

sub toggleAudio()
    if m.settings.muted = "1" then
        m.settings.muted = "0"
        showNotice("Audio on")
    else
        m.settings.muted = "1"
        showNotice("Audio muted")
    end if
    SeRegWrite("muted", m.settings.muted)
    if m.task <> invalid then m.task.muted = (m.settings.muted = "1")
end sub



' ask-and-wait dialogs
' ------------------------
sub showAsk(msg as object)
    if m.menuOpen then closeMenu()
    askId = SeInt(msg.id, 0)
    ' A reconnect can replay the ask that is already on screen.
    if m.askActive and askId = m.askId then return
    if m.prompt.busy then
        m.askQueue.Push(msg)
        return
    end if

    ' A modal dialog takes key focus away from the view, so make sure the
    ' project does not keep seeing a key that is released behind the dialog.
    clearInput()
    m.askId = askId
    m.askActive = true
    title = m.sessionTitle
    if title = "" then title = "SE! Cloud"
    m.prompt.request = {
        tag: "ask"
        title: SeTruncate(title, 60)
        hint: SeStr(msg.hint, "Answer:")
        value: ""
        buttons: ["Send", "Cancel"]
        domain: "generic"
    }
end sub

function showNextAsk() as boolean
    if m.askQueue.Count() = 0 then return false
    msg = m.askQueue.Shift()
    showAsk(msg)
    return true
end function

sub onPrompt(evt as object)
    r = evt.GetData()
    if type(r) <> "roAssociativeArray" then return
    if SeStr(r.tag, "") <> "ask" then return

    ' Cancelling / Back / a dialog that could not be shown all answer with an
    ' empty string so the runtime does not wait for its 300 s timeout.
    text = ""
    if SeInt(r.button, -1) = 0 then text = SeStr(r.text, "")
    if m.askActive and m.running then
        sendMessage({ "type": "answer", "id": m.askId, "text": text })
    end if
    m.askActive = false
    m.askId = 0

    if m.closing or not m.running then return
    if not showNextAsk() then m.top.setFocus(true)
end sub

' Housekeeping
' ------------------------
sub startHouseTimer()
    timer = CreateObject("roSGNode", "Timer")
    timer.duration = 0.1
    timer.repeat = true
    timer.observeField("fire", "onHouseTimer")
    m.root.appendChild(timer)
    m.houseTimer = timer
    timer.control = "start"
end sub

sub onHouseTimer()
    if not m.running then return
    if m.houseTicks = invalid then m.houseTicks = 0
    m.houseTicks = m.houseTicks + 1
    if m.houseTicks mod 30 = 0 then logRenderStats()

    if m.sceneDirty then
        m.sceneDirty = false
        if m.currentScene <> invalid then renderScene(m.currentScene)
    end if
    if m.penDirty then
        m.penDirty = false
        rebuildPen()
    end if

    flushOutbox()

    ' Drop the loading screen once the first frame is up and its textures
    ' have settled (or after 5 s regardless).
    if m.loading and m.sceneCount > 0 then
        waited = m.clock.TotalMilliseconds() - m.firstSceneAt
        if waited > 400 then
            if postersSettled() or waited > 5000 then hideLoading()
        end if
    end if

    if m.noticeTicks > 0 then
        m.noticeTicks = m.noticeTicks - 1
        if m.noticeTicks = 0 and m.noticeLabel <> invalid then
            m.noticeLabel.visible = false
            m.noticeBg.visible = false
        end if
    end if
end sub

' Stage reset
' ------------------------
sub clearStage()
    m.currentScene = invalid
    m.sceneDirty = false

    if m.preRoot <> invalid then m.preRoot.RemoveChildrenIndex(m.preRoot.GetChildCount(), 0)
    if m.postRoot <> invalid then m.postRoot.RemoveChildrenIndex(m.postRoot.GetChildCount(), 0)

    m.preActive = []
    m.postActive = []
    m.prePool = { img: [], rect: [], text: [] }
    m.postPool = { img: [], rect: [], text: [] }
    clearPen()

    if m.bgRect <> invalid then m.bgRect.color = &hFFFFFFFF
end sub


' Audio (forwarded to the main thread, which owns roAudioResource)
' ------------------------
sub onAudioPath(evt as object)
    path = SeStr(evt.GetData(), "")
    if path = "" then return
    if Left(path, 4) = "stop" then
        stopAudio()
        return
    end if
    if m.settings.muted = "1" or m.closing then
        DeleteFile(path)
        return
    end if
    volume = Int(Val(m.settings.volume))
    if m.settings.volume = "" or volume < 0 or volume > 100 then volume = 80
    m.global.audioVolume = volume
    m.global.audioCmd = path
end sub

sub stopAudio()
    m.stopCount = m.stopCount
    if m.stopCount = invalid then m.stopCount = 0
    m.stopCount = m.stopCount + 1
    m.global.audioCmd = "stop" + m.stopCount.ToStr()
end sub

sub onPosterStatus(evt as object)
    st = evt.GetData()
    node = evt.GetRoSGNode()
    if m.posterFails = invalid then m.posterFails = 0
    if m.posterOk = invalid then m.posterOk = 0
    if st = "failed" then
        if m.posterFails < 10 then
            m.posterFails = m.posterFails + 1
            print "[SE! Cloud] poster FAILED: "; node.uri
        end if
    else if st = "ready" then
        if m.posterOk < 3 then
            m.posterOk = m.posterOk + 1
            print "[SE! Cloud] poster ok: "; node.uri; " "; node.bitmapWidth; "x"; node.bitmapHeight
        end if
    end if
end sub

sub logRenderStats()
    if m.statLogs = invalid then m.statLogs = 0
    if m.statLogs >= 8 then return
    if m.currentScene = invalid then return
    m.statLogs = m.statLogs + 1
    ready = 0
    loading = 0
    failed = 0
    sample = invalid
    for each list in [m.preActive, m.postActive]
        for each st in list
            if st <> invalid and st.kind = "img" then
                ls = st.poster.loadStatus
                if ls = "ready" then
                    ready = ready + 1
                    if sample = invalid and st.poster.width > 8 then sample = st
                else if ls = "failed" then
                    failed = failed + 1
                else
                    loading = loading + 1
                end if
            end if
        end for
    end for
    print "[SE! Cloud] stats: scenes="; m.sceneCount; " lastSeq="; m.lastSeq; " posters ready="; ready; " loading="; loading; " failed="; failed
    if sample <> invalid then
        print "[SE! Cloud] sample node: wrapper="; FormatJson(sample.node.translation); " opacity="; sample.node.opacity; " visible="; sample.node.visible; " poster="; sample.poster.width; "x"; sample.poster.height; " at "; FormatJson(sample.poster.translation); " uri="; sample.uri
        print "[SE! Cloud] sample bounds: "; FormatJson(sample.poster.sceneBoundingRect())
    end if
end sub
