REAL WEB BROWSER 0.9.9 for GTA VI (single player, VISE script + plugin)
=======================================================================

A real web browser as an app on the in-game phone. Search, watch videos, read,
type and use tabs while you walk or drive.


YOU NEED
--------
- Game build 1.0.2.1 in a runner that VISE supports
- VISE 1.1.0 or newer, installed and working. 1.2.2 or newer is recommended, and
  needed with Darner and Larp More Better (LMB).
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
      scripts\browser\  (the whole folder: pictures and the ad blocker)
4. Start the game, take out the phone and open "Browser".


CONTROLS
--------
Cursor              Left stick / D-pad / arrow keys / mouse
Click               A / Enter / left mouse button
Select text         Hold A (or the left mouse button) and move
Scroll              Right stick / Page Up, Page Down / mouse wheel
Next / last reel    Push the right stick once / Page Up, Page Down
                    (Instagram Reels, YouTube Shorts; hold to go on)
Zoom                LB, RB / Ctrl and + -
Back                B / Backspace (outside text fields) / right mouse button;
                    on the start page it closes the browser
Menu                Y (tap) / Home (tabs, bookmarks, and pages for history,
                    camera and sound, permissions, controls).
                    In a car a tap on Y gets you out instead.
Reload              F5
New / close tab     Ctrl+T / Ctrl+W
Reopen closed tab   Ctrl+Shift+T / menu
Address bar         Ctrl+L
Copy, paste, all    Ctrl+C, X, V, A
Leave a text field  Up / Down
Close               Hold B / End
Leave, keep running Hold Y (controller or keyboard): puts the phone away, calls
                    and videos in calls go on
Click a text field and type on your keyboard. Hold a key to repeat it.
With a controller a keyboard opens on the phone, with the letters of your Windows
keyboard: D-pad or stick = from key to key, A = type (hold to repeat), B or X = close.
X also opens it, for text fields where it does not come by itself.
While you type (or the phone keyboard is open) the game ignores your keys and
the stick: no walking, driving or pause menu by accident. Esc / Start still pause.


TABS, MESSAGES AND DOWNLOADS
----------------------------
Your tabs come back after a restart. Each one loads when you open it.
Messages and questions of a website fill the screen: answer them there, Back
means Cancel. Websites that ask for your location or want to send notifications
get a "no".
Downloads: the address bar asks every time. Allowed files go to the Downloads
folder of your PC, so only allow what you trust.


Menu > Controls > "Stand still while browsing" stops your character from walking
while the browser is open (off by default). Driving still works.
"Don't look around" (on by default) keeps the camera where it is, so the mouse and
the right stick only move and scroll inside the browser.
"Keyboard plays the page" (off by default) is for games in the browser: outside
text fields the arrow keys, letters, space, Enter, Shift... go to the page and are
held as long as you hold them, and your character stays put. Home, End, F5 and
holding Y still work. The mouse or the stick moves the cursor as usual.

The menu can also ask for the desktop version of a site (this tab only) and turn
the ad blocker off. It also hides most cookie banners and closes ad popups.
It is uBlock Origin Lite by Raymond Hill, unchanged (GPLv3, see
scripts/browser/ublock/LICENSE.txt, source: github.com/uBlockOrigin/uBOL-home).
The button next to the star turns the phone sideways and back: wide pages and videos.
A video's own fullscreen button also hides the address bar; B / Backspace leaves it.


SOUND
-----
Instagram, TikTok, YouTube and Facebook start videos muted. After your first
click on the page they play with sound. Mute one with the site's own button and
it stays muted. On other sites, use the site's sound button.
Only the open tab is heard, and only while the browser is open. Calls go on.


CAMERA AND MICROPHONE
---------------------
A website can use the game as its webcam: choose "GTA VI Gameplay" in its camera
list (in Discord: the arrow next to the camera). It sends the whole game picture.
The website has to ask first, and you answer in the address bar. A red sign shows
while a website uses a camera or microphone. This part is new and little tested.

Hold Y, put the phone away or close the browser: calls and streams go on. Open the
browser again and you are back on the same page. To end a call, hang up on the
website. Other sites open in a new tab while a call is running.

With the phone's Camera app open the website gets that picture instead. Leave the
camera and the browser comes back.

Uploads: when a website asks for a file, your phone's camera roll opens. Tap a
photo to send it. (Made and tested with VODKA. The photos of LMB, Darner and
other runners are looked for in their own data folders.)
"Take photo" there opens the phone's camera on the whole screen. Walk and look
around as usual (mouse or right stick), also up and down.
  Photo  A / left click      Video  Y / V (again = stop)
  Turn the phone  X / R      Back   B / right click
  Zoom   LT RT / wheel       Filter d-pad or arrow keys left, right
While filming: X / Shift = run, Y / V or B / right click = stop.
Upright phone = upright picture (9:16), sideways = wide (16:9). Then choose "Use"
or "Retake". Videos: 30 pictures a second with the game's sound, up to 60 seconds,
about 0.4 MB per second (more when much moves). Websites have limits (Discord without Nitro: 10 MB), so the
menu has "Small files" (0.2 MB per second) on the camera and sound page. Websites that ask for a camera photo open it at
once. Your photos are kept in browser_data\camera_roll.

Screen sharing (for example in a Discord call) sends the gameplay with the game's
sound, also with the phone put away. The voices of the call are left out of it.
The browser asks once for the picture and once for the sound.
Or choose "Phone screen" in the menu: then the others see the browser (or the
Camera app while that is open), without sound, also what you type. The browser
asks every time, and the red sign says LIVE. Never your PC's desktop.


GOOD TO KNOW
------------
- Google blocks signing in from embedded browsers. Google sites work without
  an account.
- Cookies, history, open tabs and bookmarks stay on your PC, in the "browser_data" folder
  next to "plugins". Anybody with that folder may be signed in as you: never
  share it.
- At every start the browser asks GitHub for the newest version number of this mod
  and tells you in the menu if there is a newer one. Nothing about you is sent.
- The icons in the menu come from Google: opening the menu sends it the site names
  of your bookmarks and open tabs (like "reddit.com"), not the full addresses.
- Websites are real. Watch what is on screen when you record or stream.
- For single player only.


REMOVE
------
Close the game, delete the files listed above and, for your browser data too,
the "browser_data" folder.


This is an unofficial fan project. It is not made or supported by Rockstar
Games, Google or Microsoft. The icon is modelled on the Chrome logo, a
trademark of Google; the browser itself runs on Microsoft Edge WebView2.

Discord Username is same as here codechrisb, treat this is verification
