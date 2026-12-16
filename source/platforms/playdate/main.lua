import "CoreLibs/keyboard"

local keyboard = playdate.keyboard

function playdate.update()
	se_keyboardLeft(keyboard.left())
	se_update()
end

keyboard.textChangedCallback = function()
	se_keyboardChanged(keyboard.text)
end

keyboard.keyboardWillHideCallback = function(okPressed)
	se_keyboardClosed(okPressed, keyboard.text)
end

function se_showKeyboard(text)
	keyboard.show(text)
end

function se_hideKeyboard()
	keyboard.hide()
end
