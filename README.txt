REAL WEB BROWSER 0.9.2 for GTA VI (single player, VISE script + plugin)
=======================================================================

A real web browser as an app on the in-game phone. Search, watch videos, read,
type and use tabs while you walk or drive.


YOU NEED
--------
- Game build 1.0.2.1 in a runner that VISE supports
- VISE, installed and working. Made and tested with VISE 0.9.9.
- Microsoft Edge WebView2 Runtime. Windows 11 already has it.
- An internet connection


INSTALL
-------
1. Close the game.
2. Open the folder of your runner, where VISE is installed. It has a "scripts"
   and a "plugins" folder in it.
3. Copy "scripts" and "plugins" from this zip into it and let them merge:
      plugins\browser.asi
      scripts\browser.luau
      scripts\browser\icon.png
4. Start the game, take out the phone and open "Browser".


CONTROLS
--------
Cursor              Left stick / D-pad / arrow keys
Click               A / Enter
Select text         Hold A and move
Scroll              Right stick / Page Up, Page Down
Zoom                LB, RB / Ctrl and + -
Back                B / Backspace (outside text fields)
Menu                Y / Home (tabs, bookmarks, history, camera)
Reload              F5
New / close tab     Ctrl+T / Ctrl+W
Address bar         Ctrl+L
Copy, paste, all    Ctrl+C, X, V, A
Leave a text field  Up / Down
Close               Hold B / End
Click a text field and type on your keyboard. Hold a key to repeat it.


SOUND
-----
Instagram, TikTok, YouTube and Facebook start videos muted. After your first
click on the page they play with sound. Mute one with the site's own button and
it stays muted. On other sites, use the site's sound button.
Only the open tab is heard, and only while the browser is open. Calls go on.


CAMERA AND MICROPHONE
---------------------
A website can use the picture of the phone's Camera app as its webcam. It has
to ask first, and you answer in the address bar. A red sign shows while a
website uses a camera or microphone. This part is new and little tested.


GOOD TO KNOW
------------
- Google blocks signing in from embedded browsers. Google sites work without
  an account.
- Cookies, history and bookmarks stay on your PC, in the "browser_data" folder
  next to "plugins". Anybody with that folder may be signed in as you: never
  share it.
- Websites are real. Watch what is on screen when you record or stream.
- For single player only.


REMOVE
------
Close the game, delete the files listed above and, for your browser data too,
the "browser_data" folder.


This is an unofficial fan project. It is not made or supported by Rockstar
Games, Google or Microsoft. The icon is modelled on the Chrome logo, a
trademark of Google; the browser itself runs on Microsoft Edge WebView2.
