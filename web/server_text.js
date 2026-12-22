// Disk Space Analyzer web UI: the English text the payload sends that the page
// shows (errors, Clean Up reasons, progress, notes), for ts() in web/i18n.js.
// {name} matches any text. Keep in step with the payload's messages in src/.
//
// Templates are tried in order and the first that matches the whole message
// wins, so a specific one ("... the update of {id} ...") comes before a general
// one that would also match it ("... {id} ..."). What a placeholder holds is
// looked up again: "untouched for {age}" holds "40 days", itself an entry here.
// A placeholder named {n} is a number that picks the plural form.
//
// Placeholders: {id} a title ID (PPSA01325, CUSA00207); {game} a game's name,
// or its title ID when the name is not known; {label} an add-on's label (its
// folder name, letters and digits); {code} the console's error code
// (0x8095F00C); {version} a version number without the "v" (01.002.000);
// {age} how long ago, one of the durations at the end of the Clean Up group.
'use strict';

const SERVER_TEXT = [
  // ---------------------------------------------------------------- src/api.cpp: request errors

  // Another device asked while Remote Management is off in Settings.
  'Remote Management is turned off',
  'Requests that change anything must come from the app\'s page',
  'Not a setting, or not one of its values',
  'Remote Management can only be changed on the PS5',
  // Remote Management password: another device typed a wrong one, or has not typed it yet.
  'Wrong password',
  'Password required',
  'The password can only be changed on the PS5',
  // A password was set while Remote Management is off.
  'Turn on Remote Management first',
  // The password is longer than 64 characters, or has control characters in it.
  'Not a password',
  // Another device scanned the drive again while this page had items selected.
  'The drive was scanned again since these items were selected. Select them again.',
  // A scan, delete, move or report was asked for while another one runs.
  'busy',
  // The page asked to scan without saying which drive.
  'missing path',
  // The page asked to scan a folder that is not on the drive list.
  'not a storage',
  // The payload holds no scan (it was restarted): the page goes back to Home.
  'no scan',
  // The folder asked for is no longer in the scan (deleted or moved).
  'gone',
  'nothing deletable selected',
  // Move (paste) errors.
  'Items cannot be moved to this folder',
  'Installed games can\'t be moved: the console (or Playden) would lose track of them',
  'A folder cannot be moved into itself',
  // "Protect Game Saves" is the setting's name in Settings.
  'Game saves are protected, and this folder holds some. To move it, turn off Protect Game Saves in Settings',
  'Nothing to move: the items are already in this folder, or no longer exist',
  'Destination folder not found',
  // Storage report (export) errors.
  'No drive to report on',
  'No report is ready',
  'The report cannot be saved there',
  'Could not write the file. Is the drive full or read-only?',
  // Asked to update the app while a delete or move runs.
  'Wait for the delete or move to finish, then update',
  // Asked to delete or move while an update of the app installs.
  'Wait for the update to finish, then try again',

  // ---------------------------------------------------------------- src/platform.cpp, src/report.cpp: drives

  // Drive names, on Home and in the report.
  'Internal storage',
  // The PS5's M.2 expansion slot.
  'M.2 SSD',
  'Extended storage',
  // A USB drive without a name of its own; {number} is 1 to 8.
  'USB drive {number}',
  'System partition',
  // The report's title when it covers every drive.
  'All drives',
  // Where a report can be saved: the console's /data folder (reachable over FTP).
  'Console data folder (/data)',

  // ---------------------------------------------------------------- src/games.cpp, src/uninstall.cpp: game folder kinds

  // Games tab and report: what each of a game's folders holds.
  // The game itself (its installed files).
  'Game',
  'Saves',
  // Screenshots and video clips.
  'Captures',
  // The game's home screen info: name, icon, pictures.
  'Metadata',
  // A game's license file (not a software license).
  'License',
  // Data the console keeps while installing a game (PlayGo).
  'Install data',
  // A disk image (or folder) of a game that the game runs from right now (ShadowMountPlus).
  'Game image',
  // A game's .pkg file: what installs it.
  'Installer',
  // A copy of a game's files, or a disk image of it, not in use.
  'Game dump',
  // The console title Playden adds to start one of its (PC) games.
  'PS5 title',
  // A game's update (patch), the noun.
  'Update',
  'Add-ons',
  'Downloads',
  'Other',

  // ---------------------------------------------------------------- src/platform.cpp, src/uninstall.cpp: delete warnings

  // Shown before deleting the item.
  'Removes this Playden game\'s PS5 title through the console. Its files stay, and Playden offers to finish its setup again.',
  'Uninstalls the game through the console, as the home screen does: its update and add-ons go too. Saves stay.',
  'Uninstalls the app through the console, as the home screen does: its update and add-ons go too. Saves stay.',
  'Uninstalls the update through the console: the game stays, back to its first version. Saves stay.',
  'Uninstalls the update through the console: the app stays, back to its first version. Saves stay.',
  'Uninstalls the add-on through the console: the game stays. Saves stay.',
  'Uninstalls the game\'s add-ons through the console: the game stays. Saves stay.',
  'Uninstalls this Playden game: its PS5 title goes through the console, and Playden is told to forget it. Saves stay.',
  // Playden runs PC games: each has a folder that stands in for Windows.
  'A Playden game\'s Windows folder: its saves are in it.',
  'Deleting part of a game can stop it from starting. Delete the whole game to uninstall it.',
  'Deleting part of an app can stop it from starting. Delete the whole app to uninstall it.',
  // A game's disk image or folder that the game runs from.
  'The game runs from this. Deleting it breaks the game.',
  'The app runs from this. Deleting it breaks the app.',
  'The game\'s home screen info: its tile can lose its name or picture.',
  'The app\'s home screen info: its tile can lose its name or picture.',
  // One game's saves folder: the first while deleting saves is off in Settings.
  'Game saves. Protected: allow deleting saves in Settings.',
  'Game saves. Deleted saves can\'t be recovered.',
  'Part of a user profile: it can hold game saves. Trophies are kept.',
  'Part of a user profile. Game saves and trophies are kept.',

  // ---------------------------------------------------------------- src/uninstall.cpp: delete refusals and results

  // Why a delete does not start.
  'This is Playden itself: uninstall it from Playden\'s settings.',
  'This Playden game\'s files are on more than one drive: uninstall it in Playden.',
  // After a delete, when the console did not uninstall something.
  'The console refused to uninstall add-on {label} of {id} ({code}). Nothing of it was deleted.',
  'The console refused to uninstall the update of {id} ({code}). Nothing of it was deleted.',
  'The console refused to uninstall {id} ({code}). Nothing of it was deleted.',
  'The console has not finished uninstalling add-on {label} of {id} yet. Scan again in a minute to check.',
  'The console has not finished uninstalling the update of {id} yet. Scan again in a minute to check.',
  'The console has not finished uninstalling {id} yet. Scan again in a minute to check.',

  // ---------------------------------------------------------------- src/tree.cpp: delete progress and notes

  // What the delete is doing, under its progress bar.
  'Uninstalling add-on {label} of {id} through the console',
  'Uninstalling the update of {id} through the console',
  'Uninstalling {id} through the console',
  // After a delete; {game} is Playden's ID for the game (a Steam app ID, gog-<id> or local-<id>).
  'Playden could not be told about game {game}: uninstall it in Playden too.',
  // {name}: a file's name. Something (an upload, an install) wrote it after the scan.
  '{name} changed since the scan, so it was not deleted. Scan again to check it.',
  // {name}: a file's name. Part of it could not be read, by the scan or just now.
  '{name} could not be checked completely, so it was not deleted. Scan again to check it.',

  // ---------------------------------------------------------------- src/tree.cpp: move notes

  // {name}: a file's name. Something (an upload, an install) wrote it after the scan.
  '{name} changed since the scan, so it was not moved. Scan again to check it.',
  // {name}: a file's name. Part of it could not be read, by the scan or just now.
  '{name} could not be checked completely, so it was not moved. Scan again to check it.',
  // A move to another drive copies first; {name} was written during the copy, so all of it stays.
  '{name} changed while it was copied, so it was not moved. Scan again to check it.',
  '{name} could not be copied completely, so it was not moved.',
  // A move to another drive that removed the other originals; {path} is what it left there.
  '{path} changed or was added during the move, so it was kept in its old place.',
  '{path} was copied but could not be removed from its old place.',
  'More items in {path} were kept in their old place.',
  // The move failed, and something else changed or added files in its copy; {path} is that copy.
  'Part of the unfinished copy was left at {path}.',

  // ---------------------------------------------------------------- src/update/*.cpp: app update

  'Payload Manager could not check for updates',
  'Payload Manager has v{version}, which is not newer than this version',
  'An update is already being installed',
  'No update available',
  'Could not start the update',
  'Payload Manager is installing something else. Try again in a moment.',
  'Payload Manager\'s API is turned off. Turn it on in Payload Manager\'s settings.',
  'Payload Manager could not download the update. Is the console online?',
  'Payload Manager no longer has this app installed.',
  // {code} is Payload Manager's own error code (local_slot, source_removed, not_in_catalog).
  'Payload Manager can no longer update this app ({code}). Update it in Payload Manager.',
  'Payload Manager could not start the new version.',
  'Payload Manager did not answer. Check in Payload Manager whether the update was installed.',
  'Payload Manager did not answer',
  // {message} is Payload Manager's own error text, in English.
  'Payload Manager: {message}',
  // {status} is an HTTP status code (500).
  'Payload Manager answered {status}',

  // ---------------------------------------------------------------- src/cleanup.cpp: Clean Up reasons

  // Why Clean Up lists an item. "Not installed": the game is gone from the console.
  'Update of a game that is not installed',
  'Add-ons of a game that is not installed',
  'Download data of a game that is not installed',
  'Home screen info of a game that is not installed',
  'Install data of a game that is not installed',
  // ps5upload is a payload that sends files to the console.
  'ps5upload temporary file, untouched for {age}',
  // Crash dumps a homebrew payload saved.
  'Crash dumps saved by the core dump payload',
  'Unfinished Playden download, untouched for {age}',
  'Playden game files that Playden does not list as installed',
  'Left from an earlier Playden install, untouched for {age}',
  // A PS5 system software update (.pup) file.
  'System software update file: the console can install it from here',
  'Unfinished transfer, untouched for {age}',
  // ps5upload keeps an unfinished upload (.ava-part) 7 days to resume it.
  'Unfinished ps5upload upload, untouched for {age}',
  // A .partial file: ps5upload can keep these to finish the download later.
  'Unfinished download, untouched for {age}: check you will not finish it',
  // A .tmp file: any program's working file.
  'Temporary file, untouched for {age}',
  'Crash dump',
  'Log file',
  // A log a program may still have open: the console frees a deleted file's space when the program closes it.
  'Log file, written in the last hour: its space may come back only when the app writing it stops',
  // {game}: the name of the PS5 game whose name matches this PS4 game's.
  'PS4 version: a PS5 game named the same, {game}, is installed too. Check it is the same game and your saves have moved. Saves stay.',
  // Homebrew: the folder of games run by homebrew loaders.
  'The same game is in homebrew more than once: keep one',
  // A second copy of a game in homebrew, when the game runs from the other one.
  'The game runs from another copy of it in homebrew: check this one is not needed',
  // A package whose game, update or add-on was written by an install in the last hour.
  '{game} was being installed in the last hour, maybe from this: scan again later',
  // Package (.pkg) files. {reason} is one of the "This is its installer." texts
  // below; this is added on a USB or extended drive, where packages are often
  // kept on purpose.
  '{reason} Kept on this drive on purpose?',
  // Added to {reason} for a package in /data/homebrew or /data/etaHEN/games, where game loaders find games.
  '{reason} A game loader may run it from this folder: check it is not used.',
  'This add-on of {game} is installed. This is its installer.',
  'Update v{version} of {game} is installed. This is its installer.',
  'Update of {game} is installed. This is its installer.',
  // {installed}: the installed update's version; {version}: this package's.
  'A newer update of {game} (v{installed}) is installed than this v{version}.',
  'A newer update of {game} (v{installed}) is installed than this.',
  'An update of {game} is installed: check it is this version',
  // A backup: a game folder or disk image the console starts the game from.
  '{game} runs from a backup, not from an install of this package: check it is not needed',
  '{game} is installed, but runs from elsewhere: check it does not need this file',
  '{game} v{version} is installed. This is its installer.',
  '{game} is installed. This is its installer.',
  // How long ago, inside "untouched for {age}": up to 2 hours, 2 hours to a day, a day to 2 days, and 2 or more days.
  'an hour',
  '{n} hours',
  'a day',
  '{n} days',
];
