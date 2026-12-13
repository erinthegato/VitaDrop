# VitaDrop

Send files from your iPhone to your PS Vita. Open the app on the Vita, scan the QR code with your iPhone camera, pick files, and they get copied over Wi-Fi. You don't need to install anything on the iPhone.

Files are saved to `ux0:data/VitaDrop/` on the Vita.

## What you need

- A PS Vita that can run homebrew (HENkaku/Ensō) with VitaShell installed
- A free GitHub account (GitHub builds the app for you)
- The Vita and the iPhone on the **same Wi-Fi network**

## Easiest: let GitHub build it

1. On github.com, click **+** (top right) > **New repository**. Name it `VitaDrop` and click **Create repository**.
2. On the new repo page, click **uploading an existing file**. Drag in everything from this folder **except** the `.github` folder (your computer may hide it anyway). Click **Commit changes**.
3. Add the build instructions: click **Add file > Create new file**. In the name box type `.github/workflows/build.yml` (typing `/` creates the folders). Paste in the contents of `.github/workflows/build.yml` from this folder and click **Commit changes**.
4. Click the **Actions** tab. A build named "Build VitaDrop" starts on its own and takes about a minute.
5. When it shows a green check, click it, scroll to **Artifacts**, and download **VitaDrop-vpk**. It's a zip with `VitaDrop.vpk` inside.

Then skip to **Step 3: Install it on the Vita**.

Every time you change a file on GitHub, it builds a new `.vpk` automatically. To publish a version anyone can download, go to **Releases > Create a new release**, make a tag like `v1.0`, and publish it. GitHub attaches `VitaDrop.vpk` to the release a minute later.

## Or build on your own computer

### Step 1: Install VitaSDK (one time)

VitaSDK is the free toolkit that turns this code into a Vita app.

1. Follow the install guide at https://vitasdk.org. It runs `vdpm` and installs all the libraries this app uses, including `vita2d`.
2. Add these two lines to your shell profile (`~/.zshrc` on Mac, `~/.bashrc` on Linux), then open a new terminal:
   ```
   export VITASDK=/usr/local/vitasdk
   export PATH=$VITASDK/bin:$PATH
   ```
3. Check that it worked: `arm-vita-eabi-gcc --version` should print a version number.

You also need `cmake` (Mac: `brew install cmake`, Ubuntu: `sudo apt install cmake`).

### Step 2: Build the app

From inside this folder, run:

```
mkdir build
cd build
cmake ..
make
```

The first build downloads a small QR code library, so it needs internet. When it finishes you'll have **`build/VitaDrop.vpk`**.

## Step 3: Install it on the Vita

1. On the Vita, open VitaShell and press **SELECT** to start its FTP server (or use USB mode).
2. Copy `VitaDrop.vpk` to `ux0:` on the Vita.
3. In VitaShell, select `VitaDrop.vpk` and press **X** to install it.

## Step 4: Use it

1. Open **VitaDrop** from the Vita home screen. It shows a QR code.
2. Open the iPhone **Camera**, point it at the Vita screen, and tap the link that pops up.
3. In Safari, tap **Choose files**, then pick photos, videos, or files from the Files app.
4. Wait until each file says **Saved**. Press **START** on the Vita to exit.

### "Send to Vita" in the iPhone Share menu

Once it's set up, you can send any photo or file with **Share → Send to Vita**, without scanning anything. The Vita answers to the name `vitadrop.local`, so the shortcut keeps working even when its IP address changes.

Set it up once in the **Shortcuts** app. It takes about 5 minutes, and the same steps are on the upload page.

**Part 1: Make a new shortcut**
1. Open the **Shortcuts** app.
2. Tap **+** in the top-right corner.
3. Tap **New Shortcut** at the top, then **Rename**. Type **Send to Vita** and tap **Done**.

**Part 2: Put it in the Share menu**

4. Tap the **ⓘ** button at the bottom of the screen.
5. Turn on **Show in Share Sheet**.
6. Tap **Done**.

**Part 3: Handle several files at once**

7. Tap **Search for apps and actions** at the bottom.
8. Type `repeat with each` and tap **Repeat with Each**.

   ✓ You should see "Repeat with each item in **Shortcut Input**", then "End Repeat". If it says **Items**, tap it and choose **Shortcut Input**.

**Part 4: Send each file to the Vita**

9. Search `get contents of url` and tap **Get Contents of URL**.
10. If it appeared under **End Repeat**, press and hold it and drag it **up**, between the two Repeat lines.
11. Tap the blue word **URL** and type `http://vitadrop.local:8080/upload`
12. Tap the small **arrow** on the right of this action to show more options.
13. **Method:** tap **GET** and choose **POST**.
14. **Headers:** tap **Add new header**. In **Key**, type `X-File-Name`
15. Tap the **Text** box next to it. In the bar above the keyboard, tap **Repeat Item**.
16. Tap the blue **Repeat Item** bubble you just added and choose **Name**.
17. **Request Body:** tap **JSON** and choose **File**.
18. Tap the blue word **File** and choose **Repeat Item**.

**Part 5: Finish**

19. Search `show notification` and tap **Show Notification**. It goes at the bottom, after End Repeat, which is right.
20. Tap **Hello World!** and change it to **Sent to Vita**.
21. Tap **Done** in the top-right corner.

Your finished shortcut should read:

```
Repeat with each item in [Shortcut Input]
    Get contents of http://vitadrop.local:8080/upload
        Method: POST
        Header: X-File-Name = [Repeat Item › Name]
        Request Body: File = [Repeat Item]
End Repeat
Show notification "Sent to Vita"
```

**Try it:** with VitaDrop open on the Vita, open a photo in **Photos**, tap **Share**, scroll down and tap **Send to Vita**.

The first time you use it, allow the shortcut to connect and to find devices on your local network. If your router blocks `.local` names, replace `vitadrop.local:8080` with the address shown under the QR code on the Vita.

Files without an extension (like photos from the Share menu) get the right one added automatically, such as `.jpg` or `.mov`.

### Auto-install .vpk files

VitaDrop can install apps for you. Press **SQUARE** on the Vita so the button at the bottom says **Install: On**. From then on, every `.vpk` you send is installed straight away, just like installing it in VitaShell, and the `.vpk` is deleted afterwards to save space. The screen shows **Installed** and the app's name when it's done. A newer build installs over the old one and keeps your save data.

VitaDrop remembers the setting. Press **SQUARE** again to turn it off. Other files are saved as usual either way.

While it's on, anyone on the same Wi-Fi could install an app on your Vita, so only turn it on at home.

The address `http://vitadrop.local:8080/status` answers with one line saying what happened last (for example `Installed LSPDFR: Vita Edition`). If you ask for it while an install is running, it waits until the install is done, so a shortcut can use it to tell you the result.

### "Install latest game build" shortcut

This iPhone shortcut downloads the newest `.vpk` from a GitHub release, sends it to VitaDrop and tells you when it's installed. It's set up for `erinthegato/LSPDFR-Vita-Edition`; change the address in step 1 for another repo.

Because that repo is private, the shortcut needs a GitHub token that can only read it:

1. On github.com, go to **Settings > Developer settings > Personal access tokens > Fine-grained tokens > Generate new token**.
2. Name it `Vita shortcut`, pick an expiry date, and under **Repository access** choose **Only select repositories** and pick the game repo.
3. Under **Permissions > Repository permissions**, set **Contents** to **Read-only**. Click **Generate token** and copy it.

In the **Shortcuts** app, tap **+**, rename the shortcut **Install latest build**, then add these actions in order (search for each name at the bottom). Wherever it says `TOKEN`, paste your token, so the value reads `Bearer ` (with the space) followed by the token.

1. **Get Contents of URL**: `https://api.github.com/repos/erinthegato/LSPDFR-Vita-Edition/releases/latest`. Tap the arrow, add header `Authorization` = `Bearer TOKEN`, and header `Accept` = `application/vnd.github+json`.
2. **Get Dictionary Value**: get **Value** for key `assets`.
3. **Get Item from List**: **First Item**.
4. **Get Dictionary Value**: get **Value** for key `url`.
5. **Get Contents of URL**: tap **URL** and choose **Dictionary Value**. Add header `Authorization` = `Bearer TOKEN`, and header `Accept` = `application/octet-stream`.
6. **Get Contents of URL**: `http://vitadrop.local:8080/upload`. Method **POST**. Header `X-File-Name` = `game.vpk`. Request Body **File**, and choose **Contents of URL** (the file from step 5).
7. **Get Contents of URL**: `http://vitadrop.local:8080/status`.
8. **Show Notification**: tap **Hello World!** and choose **Contents of URL**.

Open VitaDrop on the Vita (with **Install: On**), then run the shortcut.

### Game updates straight from GitHub (no phone needed)

VitaDrop can download a new game build from a GitHub release and install it by itself over Wi-Fi.

**Set it up once:**

1. Open VitaDrop on the Vita, and open its page on your phone (scan the QR code).
2. Tap **Game updates from GitHub**.
3. The repo is filled in as `erinthegato/LSPDFR-Vita-Edition`. Change it for another game.
4. If the repo is private, paste a token (the page shows how to make one: **Contents: Read-only** for just that repo). A public repo needs no token.
5. Tap **Save and check for updates**.

**After that:** open VitaDrop. It checks GitHub as soon as Wi-Fi connects. When the screen says **Game update v0.x ready: press SELECT**, press **SELECT**. VitaDrop downloads the newest release's `.vpk`, installs it over the old version (your save data stays), and shows **Installed** when it's done. Press **SELECT** any time to check again.

The repo and token are saved in `ux0:data/VitaDrop/.github`. The last installed version is in `.github_installed`. The game repo needs a published **release** with a `.vpk` file attached; VitaDrop takes the first `.vpk` in the newest release.

### Buttons

| Button | What it does |
|---|---|
| **SELECT** | Check GitHub for a game update, and install it when one is ready |
| **SQUARE** | Auto-install `.vpk` files on / off |
| **CIRCLE** | Music on / off |
| **TRIANGLE** | Screen off (transfers keep going) |
| **START** | Exit |

### Music

VitaDrop plays a relaxed, original bossa-nova tune made by a small synthesizer built into the app, so there's no music file. Press **CIRCLE** to turn it off. To change the song, edit the note tables at the top of `src/music.c`.

### Screen-off mode (saves battery)

Press **TRIANGLE** to turn the Vita's screen off. VitaDrop keeps receiving files in the dark. Press any button to turn the screen back on.

While VitaDrop is open, the Vita won't go to sleep by itself, so close the app when you're done.

**Don't use the power button during a transfer.** It puts the Vita into real sleep, which pauses everything, including Wi-Fi, so any upload in progress stops. When you wake the Vita, VitaDrop reconnects by itself. Just choose the file again on your iPhone.

## Troubleshooting

- **"Waiting for Wi-Fi..." stays on screen**: connect the Vita in Settings > Network > Wi-Fi Settings, then reopen the app.
- **Safari can't open the page**: make sure the iPhone is on the same Wi-Fi network, not mobile data. Some guest or public networks block devices from talking to each other.
- **The same file name sent twice**: the second copy is saved as `name (1).ext`, so nothing gets overwritten.
- **iPhone photos arrive as .jpg instead of .heic**: that's normal. iOS often converts photos when Safari uploads them.
- **Game update says the token is wrong or expired**: make a new token and paste it on the page again. **No release found** means the repo has no published release yet, or the token can't see that repo.
- **Game update says the certificate wasn't accepted**: check the Vita's date and time in Settings.
- **Upload failed**: the connection dropped or the memory card is full. A half-finished file is deleted automatically.

## How the code is organised

| File | What it does |
|---|---|
| `src/main.c` | Starts everything, connects to Wi-Fi, handles the buttons |
| `src/ui.c` | Draws the Vita screen (the colours for the theme are at the top) |
| `src/music.c` | The background music: a tiny synthesizer and the song's notes |
| `src/mdns.c` | Answers `vitadrop.local` on the network so the shortcut can find the Vita |
| `src/server.c` | The small web server that serves the upload page and saves files |
| `src/vpk_install.c` | Installs a received `.vpk` (unzips it, writes `head.bin`, asks the Vita to install it) |
| `src/sha1.c` | A small SHA-1, used to sign `head.bin` |
| `src/github_update.c` | Checks GitHub for a new release and downloads and installs it (uses curl, OpenSSL and cJSON) |
| `certs/roots.pem` | Root certificates for talking to GitHub securely (the Vita's own list is too old) |
| `tools/head_bin.cmake` | Downloads VitaShell's `head.bin` template at build time |
| `tests/` | Tests for the installer that run on a normal computer: `sh tests/run_tests.sh` |
| `web/index.html` | The upload page your iPhone sees |
| `src/page_html.h` | `web/index.html` turned into C code. After editing the page, regenerate it with `python3 tools/embed_html.py` |
| `sce_sys/` | The app icon and LiveArea images |

## Security note

While VitaDrop is open, anyone on the same Wi-Fi network can upload files to the Vita (uploads only, so they can't read or delete anything). With auto-install on, they could also install an app. The GitHub token is stored as plain text on the memory card, so give it read-only access to one repo only. Close the app when you're done, and avoid using it on public Wi-Fi.

## Credits

Installing `.vpk` files uses the same method as [VitaShell](https://github.com/TheOfficialFloW/VitaShell) by TheFloW, including its `head.bin` template, which is downloaded when the app is built. VitaShell is licensed under the GPL-3.0. Game updates use [cJSON](https://github.com/DaveGamble/cJSON) (MIT), downloaded at build time, and VitaSDK's curl and OpenSSL.
