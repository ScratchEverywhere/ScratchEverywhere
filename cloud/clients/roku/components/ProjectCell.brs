sub init()
    m.thumbBg = m.top.findNode("thumbBg")
    m.thumb = m.top.findNode("thumb")
    m.title = m.top.findNode("title")
end sub

sub onLayout()
    w = m.top.width
    h = m.top.height
    if w <= 0 or h <= 0 then return
    thumbH = Int(w * 3 / 4)
    m.thumbBg.width = w
    m.thumbBg.height = thumbH
    m.thumb.width = w
    m.thumb.height = thumbH
    m.title.translation = [2, thumbH + 4]
    m.title.width = w - 4
    m.title.height = h - thumbH - 4
end sub

sub onContent()
    content = m.top.itemContent
    if content = invalid then return
    onLayout()
    m.title.text = content.title
    m.thumb.uri = content.hdPosterUrl
end sub

sub onFocus()
    if m.top.itemHasFocus then
        m.title.color = &hFFFFFFFF
    else
        m.title.color = &hC8C8C8FF
    end if
end sub
