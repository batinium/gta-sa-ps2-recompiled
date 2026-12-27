# Multiplayer

Up to eight people in one San Andreas (the host chooses; four unless it asks for more), each with their own copy of the game on their own computer or phone. One starts a game, the
others join. You see each other in the same streets, drive, ride in each other's cars and shoot out of them. It is new and
experimental: expect rough edges, and please report them.

Couch co-op (two controllers, one screen) is a different thing: [Two players](CONTROLS.md#two-players).

## Play

The game is made so that Windows, Mac, Linux, Android, iPhone and iPad play together; not every one has been tried yet ([what has](#not-there-yet)). Everybody needs the same version of the
game, 0.1.3 with 0.1.3; the system, the kind of disc image and how the game was built make no difference. Other mods than the host's are only pointed out.

The short way is the **Multiplayer** button in the launcher, beside Play:

- **To host:** press *Host a game*, then *Copy invite* (on a Mac also *Share...*) and send it to your friends, then *Start and host*. The game
  starts and waits for them. The round arrow beside the copy button makes a new code; the old one opens nothing any more.
- **To join:** press *Join a game*. A game in your network is in the list by itself: choose it and type the code. Or copy your friend's whole
  message and press *Paste*. Then *Start and join*. You join by yourself.

Everything else is under *More options*: how many can play, and the world you play in, each player for himself:

- **Free roam** (the usual choice) puts you into San Andreas at once. [More below](#free-roam).
- **My story save** loads your own save, with your own progress. Missions wait until you leave the others. A new game has to get through its
  first mission before others can join.

*Start without mods* leaves your mods out of that one start. Nothing is uninstalled, and Play has them again.

In a running game, load a save or start a new game first, then open **F2 > Multiplayer** (the gear on a touch screen).

- **To host:** *Host a game*, choose how many can play, press *Start the game for others*. Then press **Copy invite** and send the message to
  your friends (*Share invite* on a phone). It holds your addresses, the eight-letter **join code** and the game's version.
- **To join:** copy the host's whole message and press **Paste invite**. The game tries every address in it until one answers. Games on the
  same Wi-Fi or cable network are also listed by themselves under *Games nearby*: choose one and type the code.
- **By hand:** the host's *Invite a friend* shows the addresses too: *Your address* for the same network, *In another network* for a hotspot your phone or
  computer has opened, *In your VPN* for Tailscale, ZeroTier and the like. The friend types one under *More > Join by address*, with the code.
- **Your name** is made up at first, such as `pickle16`. Change it under *More*, or in a game on your own line in the list.
- **Over the internet:** [the code alone](#join-with-the-code-alone), or a VPN that puts you in one network, such as Tailscale or ZeroTier, and the invite.
  [More ways, and a game that stays open](#over-the-internet-and-a-game-that-stays-open).
- **In a game** the page shows who is here. *Race, fight and more* starts a game for all, *Invite a friend* has the code and the message, and *Host settings*
  has who may join and the rules (a guest reads them under *Rules*).

### Over the internet, and a game that stays open

| Way | How |
|---|---|
| **A VPN** (the easy one, and the one we have tried) | everybody installs Tailscale or ZeroTier and joins the same network. Then the invite works as at home |
| **An open port** (not tried by us) | pass UDP port 7777 on to the host's computer in the router. Friends use *Join by address* with your public address and `:7777`, and the code. You don't need a fixed address: if yours changes, send the new one. Another port outside works too: let the router pass, for example, 40000 on to 7777, and friends type `:40000`. The port is open to everybody: keep the join code on. It cannot work with a provider that gives several customers one address (CGNAT), and mostly not over mobile data |

There is no server program to play on. **The host's game is the server**, so a small server is a computer at home that runs the game and hosts: it needs the game built from a disc,
its player takes one of the places, and when that game closes, the session is over for everybody. Who joins again later finds it under the same address and code.

The host's line carries everything, and with more players it needs much more upload. With all players close together, measured without the game's other work:

| Players | Upload of the host |
|---|---|
| 2 | up to 0.3 Mbit/s |
| 4 | up to 1.2 Mbit/s |
| 6 | up to 2.6 Mbit/s |
| 8 | up to 4.5 Mbit/s |

### Join with the code alone

Two homes cannot find each other by themselves. A very small server, the *meeting point*, tells each game where the other one is; then they talk directly. With it
*Host a game* (later *Host settings*) has one more choice, **Who can find this game?**

| | Who gets in | What goes out |
|---|---|---|
| **Only this network** (the usual) | your Wi-Fi, a hotspot, a VPN such as Tailscale. Nobody else gets an answer, even with an open router port | nothing to anybody else |
| **Friends with my code** | anybody who has your code, from anywhere | the meeting point is asked while you host |

In the launcher the same choice is *Host a game*, then **In the same place** or **Somewhere else**; the friend types the code under *Join a game*.

The code is good for an hour; the page shows how long still. Then the game makes a new one by itself, also when you start anew with one that is older. Nobody who plays notices. Who
comes later, or left and comes back, needs the new one: the host reads it once on the screen and finds it on the page, to copy or share. While somebody is on the way in or waits for
your yes the code does not change. The short code for your own network does not run out.

The friend presses **Join with a code**, types the twelve letters, reads whose game it is and how many play, and presses *Join*. Invites, addresses and
games in your network work as before, also while the meeting point is down. Started with *Start and join* in the launcher, the game joins by itself
when it finds your friend's.

**What to know.** You and whoever joins see each other's internet address: every direct connection works that way, and before the first time the game says so.
An address can tell the town and the provider, not the name or the street. Somebody who has it can send junk to it, which can slow your line; with most
providers you get a new one by switching the router off for a while. So give the code only to people you trust. To stop, end the game or press *New code*. A VPN shows the others
only its own addresses.

**No promises.** The meeting point is a free hobby service without any guarantee: it can be slow, full or switched off at any time. We do not know, check or moderate who plays with whom. You play with others at your
own risk, so only with people you trust.

**Do you pass on a router port?** Choose *Friends with my code*. With *Only this network* the game answers nobody from the internet; the page tells you when it has kept somebody out.

**When it says that your networks do not allow a direct connection:** both routers hide you behind a port that changes for every partner, or one does and the other lets nothing in. Common
with mobile data, some providers, hotels, offices. A VPN or a security app that works as one (Kaspersky on Android does) causes it too: pause it and join
again. Otherwise use the same Wi-Fi, Tailscale on both devices, or let the other one host. It uses IPv4 only.

How the server works, what it stores, and how to run your own: [server/meeting](../server/meeting/README.md).

### What the others can see

| Who | Sees |
|---|---|
| **the players in your game** | the name you typed, where you are and what you do, your car, weapon and clothes, the sign behind your name (the host). Your network address: the host sees each guest's, a guest the host's; over the internet that is your internet address |
| **who has your code and has not joined** | your name, how many play, the version. Not your address: that comes with *Join* |
| **somebody in your Wi-Fi, while you host** | the same, with the address of your device in that Wi-Fi |
| **the meeting point** | your internet address, as every website you open does. Since the version after 0.1.2 also which game you play, San Andreas or another one. Not your code, your name or what happens in the game ([in detail](../server/meeting/README.md#in-short)) |
| **anybody else** | nothing |

### Who may join

The host decides, with or without the internet. The players are on the page itself, the rest under *Host settings*:

- **The dot** before a name is the connection: green good, yellow slow, red no answer for some seconds. The words beside it say the same.
- **Press a player** in the list: *Kick* (out now, may come back after a minute) or *Block* (out, and never again into your games). The host sees a sign such as `#4F2A` behind each name, so that two
  players with the same name are told apart.
- **Vote to kick**: any player presses another one and asks the rest. Everybody else gets a message and answers on this page, within 30 seconds. More than half must say yes, not counting the player it is about: with
  three players both others, with four two of three. No answer is a no. Who is voted out can come back after five minutes. The host's game counts the votes, and the host cannot be voted out. One vote at a time; a player
  can start one every two minutes, and after a failed vote the same player is left alone for five.
- **Lock the game**: nobody new. Who has been in comes back, for instance after a crash.
- **Ask me before somebody joins**: on at the start. A message over the game says who wants in: press **Y**, hold D-pad right on a pad, or tap it, and the page opens with the question.
  After half a minute it shrinks to one line and stays until answered. Opening the page does not answer by itself. Who has been in this game comes back without asking.
- **New code** (under *Invite a friend*): the old one opens nothing any more, who is in stays.

A block goes by a key that each installation makes for itself and proves, not by the name. Every host sees another key, so two hosts cannot compare their guests, and the meeting
point sees none. The address counts only for the next ten minutes, as whole homes and mobile providers share one. Who installs the game anew has a new key: then a new code is the
way. The list stays on your device, and *Blocked players* undoes a block.

### Free roam

No menu, no opening mission, no save needed: a few seconds after the start you stand in Grove Street with some money and two guns, or beside
your friend when you join. All cities are open.

- **What is there:** traffic, gangs, police, shops, gyms, garages, pickups, houses to buy and to save in, and the side jobs: taxi, vigilante,
  paramedic, firefighter, shooting ranges, races of mods.
- **What is not:** the story. There are no mission markers, no calls and no cutscenes.
- **It has its own saves.** Save in a house, such as CJ's in Grove Street. The next free roam goes on from there, with the same clothes, money
  and cars in the garage, with or without friends. Your story saves are never read or changed, and the story never sees a free roam save.

**Create your CJ.** When a free roam begins without a save you make your CJ first: haircut, clothes, tattoos, fat and muscle, with CJ beside the list.
*Start* goes on with him, *Skip* takes CJ as the game has him. Left and right try the next piece, Enter opens the whole list; turn CJ with a drag beside
the list, L2 / R2 or the first choice. Everything comes from your own game's shops, with their names, mods included, and costs nothing here. He is in your
save the next time you save, and what he wears hangs in the wardrobe at home, as if you had bought it.

Later it is in the menu: **F2 > Create your CJ**, in free roam only. The game goes on meanwhile: the others play and see you stand there, and nothing can
hurt or move you. Another player at the very same spot, as after a start together, is not drawn while you pick. Not while the police are after you, within ten seconds of a hit between you and another player, in a vehicle, indoors, or during a race, a fight or a job; when a fight begins the screen closes and
keeps what you picked. *Undo everything* brings back CJ as he was.

**Stats.** Everybody plays with the stats their own CJ has, or the host lets everybody have the same: *F2 > Multiplayer > Stats*, while the game runs, for
free roam. *Own stats* is the start; the choice is kept for your next game. The guests read it when they come in and when it changes.

*Same for everyone* means: 100 points of health and at most 100 of armour; stamina, muscle, breath under water, driving, motorbikes and bicycles
half trained; the middle skill with every gun (no second pistol in the other hand); three gang members at most; and no rewards of side jobs that
make somebody tougher (never tired, fast reload, fireproof, more health or armour).

- **Your own stats stay yours.** They are not changed, only not asked. What you train meanwhile counts for your own, and a save has your own
  numbers, also one made while you play together. They count again the moment you leave, the host leaves or the connection ends.
- CJ looks as before: thin, fat or strong.
- A friend with an older version of the game can still join; that friend goes on with their own stats.

Good to know:

- Your system may ask whether the game may accept connections or use the local network. Multiplayer needs a yes. When Windows blocks the game, the launcher and
  F2 > Multiplayer say so and open Windows' page for it.
- When somebody dies or is arrested, the cars in the street around the others may vanish and fill up again: near each other you share one traffic, and the game clears it
  when it moves a player to the hospital or the police station.
- Your save stays yours. Money, weapons and progress are your own, and nothing of the others gets into your save.
- **Saving.** In free roam: at any save disk. With a story save the disks are away while you are connected, as during a mission: leave the game
  first (F2 > Multiplayer), save, and join again. Quick save, quick load and autosave are off while you are connected, in both.
- In a story save missions cannot be started while you are connected, and you have to finish or leave one before you host or join.
- Achievements are off from the moment you host or join until you close the game. The page says so before you press anything.
- A game that does not answer is asked again for five minutes, so a friend may join before the host is ready.

### It does not connect

After ten seconds without an answer the game says why, as far as it can know, and what to check (F2 > Multiplayer). It goes on asking meanwhile. **Check connection**,
on the launcher's Join page and in F2 > Multiplayer > More, asks your friend's game once and says *Reached, 12 ms* or the reason. You do not join by it.

1. **The host's game has to run**, past the loading screen, on a phone in front.
2. **The host's system has to allow it.** Windows, Mac and iPhone ask once whether the game may be reached or use the local network.
   - Windows asks when you press *Start and host* in the launcher the first time, before the game starts. Say yes.
   - Windows, after a No: *Allow an app through Windows Firewall*, find the game, tick private and public. The host's page says when Windows blocks the game and
     opens that page.
   - Mac: System Settings > Privacy & Security > Local Network. iPhone: Settings > Apps > the game > Local Network.
   - Linux asks nothing. If a firewall is on (`ufw`, `firewalld`), the host has to let UDP port 7777 in, for instance `sudo ufw allow 7777/udp`. Guests need nothing.
   - iPhone also asks before *Paste invite* may read what you copied: *Allow Paste*.
3. **The same network.** Both in the same Wi-Fi; guest Wi-Fi often keeps devices apart. In different homes: the same VPN, such as Tailscale, on for everybody.
4. **The same version of the game**, and a fresh invite: addresses change.

Nothing here changes a setting of your system; the buttons only open its pages. What each system lets the game know:

| | It can tell | It cannot tell |
|---|---|---|
| Windows | no network; its own firewall blocks the game, or has not asked yet | another firewall or security app, a router |
| Mac, iPhone | no network; only mobile data (iPhone); that the local network is refused: Apple has no question for that, so the game goes by how sending fails | a refusal that fails in another way; then it reads *No answer* |
| Linux | no network; a firewall that refuses sending | a firewall on the way in |
| Android | no network; only mobile data | a router that keeps devices apart |

Nobody can tell from outside why a device stays silent. *Nobody has asked yet* on the host's page means just that; *Yes* means a question from another device has arrived.

### A new game, or friends who are not equally far

Without a save, free roam is the easy way. A brand-new story game works too. Nothing starts during the opening and the first mission: *Finish your mission: multiplayer starts
after it*. It starts by itself two seconds after the mission has ended, also when you have failed it. (By hand, the page asks you to finish or leave the mission.)

Somebody who has just begun can play with somebody who has finished the story. Everybody keeps their own story, and nobody's moves on
while you are connected. The only thing the host opens for everybody is the map, with the rule *Whole map open*.

### When the host's game closes or crashes

The host's game is the server. When the host ends the game or closes it, it ends for everybody, and each player goes on alone.

When it **crashes**, or the line is cut, the guests do not have to do anything:

1. After 10 seconds of silence the guests read *Connection lost, looking for the host...* They keep playing. The other players and their cars
   are gone meanwhile, and missions can be started.
2. The host starts the game again, loads the save and presses *Start the game for others*. The join code and the port are the same as before.
3. The guests are back by themselves. Who has started a mission comes back after it.

The guests look for five minutes (a mission does not count), then they read that the host did not come back. A new code, or a seat somebody
else has taken, ends it at once. The streets start anew, and everybody has what their own game has: nothing is kept for the others.

### On a phone, or with a controller

Nothing needs a keyboard. While you host or are in somebody's game, the touch controls have a button with **two people** at the top: it opens this page,
and closes it. It can be moved or switched off like every other button (*Customize screen > Move and resize buttons*). Before that, the gear at the top opens the settings. Every row of the page is one tap, the arrow
leads back, the cross closes it. *Paste
invite* joins without typing. To type an address or a code, tap the field: the form stays in the upper half, above the phone's keyboard. With a controller
you pick letters with the D-pad.

**Another app in front**, for instance to send the invite: the page is as you left it when you come back. Your game goes on only as long as the phone
lets it run in the background, which can be a few seconds. If you host, your friends stay in for that time. After that they read *Connection lost,
looking for the host...*, look for up to five minutes, and are back by themselves soon after you return. If you are the guest, your game finds the host
again by itself. For a long evening a computer is the better host.

### What you share

| Shared | Everybody has their own |
|---|---|
| the other players: walking, running, jumping, crouching, aiming and shooting, their weapon, their car with its colours | the police and the wanted level |
| names over their heads, dots on the radar and the map, names on the zoomed map | money, weapons, health, clothes, progress; in free roam the host can lend everybody the same stats |
| the host's time of day and weather | pickups, parked cars of missions, garages |
| traffic and pedestrians, while you are within about 80 m of each other | traffic and pedestrians, when you are further apart |

**Riding along.** Stand next to a friend's car and press the button that enters cars. Press it again to get out. You have to be on foot: in a
car of your own the button gets you out of that one first. A car takes as many friends as it has seats; bicycles, tanks and toy cars take none.
When every seat is taken you read *This car is full* and stay where you are. Two who want the last seat at the same moment: one gets it.
With a pistol, a Micro
SMG or another small gun in your hand, the fire button or the look left / right buttons lean you out of the window; aim with the camera.

**The radio.** Everybody in a car hears the driver's station. The driver changes it or switches it off, the passengers' radio buttons do nothing
meanwhile. Only the station is the same, not the song or its second: every game plays its own copy of the station. When you are out of the car, your own radio is as before.

**How far apart?** As far as you like: the whole map. Beyond 200 m you do not see each other in the world any more, only on the map. Open it in the pause menu and zoom in: everybody has a dot in their colour with the name beside it. The colour goes with the player number and is the same in every game.

**The pause menu** stops only your own game. The others see you stand there, and your car keeps the friends who ride along. You stay in for as long as you like. Afterwards
your game catches up: a car that was taken is gone, one that blew up is a wreck, and what was shot or thrown at you meanwhile does nothing.

**A car that blows up** blows up for everybody, and whoever sits in it dies.

**Rules.** The host chooses three things for everybody, before or during the game; the guests see them on the same page:

- *Trainer and cheats*: off for everybody at the start, the host included, or allowed. Off covers the F5 trainer's actions, god mode and the other permanent
  switches, and the game's own cheat codes. Mods keep working, and a mod can still change the game.
- *Players can hurt each other*: off at the start. On, bullets, fists, explosions and cars hurt the other players, and everybody reads who got
  whom. God mode protects whoever uses it, so a fair fight needs the trainer off.
- *Whole map open*: on at the start. Everybody can go to every city: no roadblocks, and no police because a part of the map is still closed in their own
  story. It is lent, not given: your save and your story stay as they are. If the game ends, or the host turns this off, while you are in a part that is
  closed for you, you read it and have three minutes to drive back before the police come. The roadblocks return once you are home. Three things follow your own
  story all the time: where trains stop, which flights are sold, and who drives on the Gant Bridge.

**Your CJ and your skin.** Everybody sees you as the person you play in your own game: your CJ with his own clothes, hair, tattoos, muscles and fat, or the pedestrian
you picked under F5 > Player > Skin. A person who comes from a mod is shown as CJ, as the others may not have that mod.

- Only what you wear is told, never a file. A piece from a mod is seen by those who have the same piece; for the others you wear the plain one there (the white vest, the short
  hair, jeans, bare feet, or nothing where nothing has to be).
- Would you rather see everybody as your own CJ, as before 0.1.3? *F2 > Multiplayer > How the others look*, while you are connected. It changes only your screen.
- A player with an older version sees everybody as their own CJ, and is seen like that.

**Shops, houses and other interiors.** You see each other when both are in the same one, and each goes out alone. A door that your own
story has not opened stays closed for you, also when your friend can go in. In free roam nothing rests. In a story save multiplayer counts as a
mission for the game, so some things wait until you leave:

| In a story save, while you are connected | |
|---|---|
| barber, clothes, tattoos, wardrobe, Ammu-Nation, restaurants, garages for painting and tuning | work, once your own story has opened them |
| houses | go in and out; the save disks are away |
| side jobs (taxi, vigilante and the others), buying houses and businesses, gyms, flying, driving, boat and bike school, stadium events, street races, pool, arcade games, basketball, betting shops, girlfriends | closed |
| casinos, clubs, bars | go in; not everything in them works (not tried) |
| rooms that only appear in missions | closed, as always |

What you do to CJ is yours and stays: hair, clothes, tattoos, muscles and fat are still there after you leave, and in your next save. The others see
it a moment after you leave the shop.

### Not there yet

- Missions together, and the host's progress for everybody.
- CJ's walk with a lot of muscle or fat: the others see the body, with the ordinary walk.
- Swimming and climbing (they glide), steering wheels, opening doors, visible damage, trains.
- Chat.
- Tear gas and Molotovs against another player: they see the cloud and the flames, which do nothing to them or to the persons of their game.
- The others' flamethrower, fire extinguisher and spray can, and the weapons of tanks, helicopters and planes: each player sees only their own.
- With the trainer allowed, everybody uses their own: god mode, money and weapons stay their own, a car they make and drive is seen by all, the
  time and the weather are always the host's.

What has been tried:

| Together | How | Result |
|---|---|---|
| Windows and Mac | two computers, in one network and through Tailscale, each as the host | search, invite, address and code, streets, a ride, back after a pause |
| Android and Windows | a phone as the host on mobile internet | a race included |
| Android and Mac | the Android **emulator**, as host and as guest | search and *Check connection* in the launcher, invite, a ride, back after another app was in front |
| iPhone and Mac | the iOS **simulator** as the host | search, invite, a ride, back after a pause |
| Linux | the game and the launcher build and the game runs | no game with others yet |

A real iPhone or iPad, a Steam Deck and a Linux computer in a game with others have not been tried. An emulator or a simulator says nothing about Wi-Fi, the questions a phone
asks, or speed. Also tried: four games on one computer, also over an artificial bad line. Reports are welcome, most of all from eight people on eight computers.

## Races

While you are connected, press **R**. With a controller hold **Select** (View, Create, Minus) and press **up** on the D-pad;
with touch controls tap the two people at the top, then *Race, fight and more > Race each other*, or during a race the line with your place and time (**Leave**).
*F2 > Multiplayer > Race, fight and more > Race each other* opens the same menu. There is nothing to install, and it works with *Start without mods* too, in free roam and in a story save.

- **Race to my map marker**: put the target on the pause menu's map first. The race goes there along real roads.
- **Ready-made tracks**: ten, each with a small map before you choose it, at least three in each part of the map: short streets, hills, the country, laps, and Mount Chiliad by bike.
- **Make a track**: drive, press Y for each checkpoint, N to take one back, R to save (or the same buttons as below). Yours are under *My tracks*.

The others are asked: **Y** joins, **N** does not (controller: Select + right, Select + left; touch: buttons). Everybody who joins is brought to the start, and after
3, 2, 1 you drive through the red columns. Hold Y (Select + right) for a second when you are stuck, or tap *Back to checkpoint*: back to the last checkpoint. At the end everybody sees the times.

**Everybody drives the same car**, new and in a colour like your dot on the map. It is a Sultan (a Sanchez down Mount Chiliad), so nobody has to choose anything. Whoever
makes the race can change it for all while the others are asked: **R** (Select + up, or the button *Change the car*), then one of 25 cars and bikes: fast, sport, muscle,
off-road, bikes, fun. The others see the car in the invitation, and a change at once. The race waits while you choose, and once everybody has answered there are five seconds
left for it; Y starts at once. Your choice is there again next time (not on Mount Chiliad), and *Options* in the race menu has it too.
After a wreck, or back at a checkpoint, it is the same car again. When the race is over for you, you are back where you were before it, and so is your own car, as it was.

All have the same car, but not always the same handling: a mod that changes how a car drives or looks does so only for the player who has it. Cars that a mod adds are not in the
list. A player with the first version of the races (an older copy as a mod) still joins, but drives their own car.

**The streets are empty** for everybody in a race, until it is over for all: no traffic, no parked cars, nobody on foot. Then they fill again.

**Who has finished is a ghost** until the race is over for everybody: nobody who still races sees, hears or can touch them, and they go through the others' cars. Ghosts do not see each other either. A ghost cannot get out of the car. After three seconds of results the view goes to the best placed player who
still races:

| | Keyboard and mouse | Controller | Touch |
|---|---|---|---|
| watch the next one | left click | Cross (A) | tap the screen |
| your car, and back to watching | F | Triangle (Y) | *Drive as spectator*, *Watch the others* |

The order and the times stay on the side. While you watch, your car is out of the world; when the race is over, or the connection ends, you and your car
are back where you last stood on the road. If your car is wrecked or lost as a ghost, you watch. Who gives up is a ghost too, and N (Select + left, *Leave*) ends that.
With two players the first one home watches the other; alone nothing changes.

The races speak the language of the game's menus (F2 > General > Language > Menu language); everybody sees their own.

Nobody can race during a mission, and while nobody is connected there are no races and R does nothing.

Your tracks, best times and options are in the folder `races` of the data folder. The keys can be changed there too: a file `settings.ini` with lines like
`menu = T`, `yes = Y`, `no = N`. What each file of the races does: [its README](../examples/mods/multiplayer-race/README.md).

## Fights

A small deathmatch, for two to eight. *F2 > Multiplayer > Race, fight and more > Fight each other* opens its menu, and so does the last row of the race menu (**R**, Select + up).
Nothing to install, as with the races.

- **Until**: first to 5, 10 or 20 kills, or 5 or 10 minutes.
- **Weapons**: pistols, mixed, heavy, or fists. Everybody gets the same, with full health and no armour.
- **Place**: here, where you stand, or one of three ready places: the docks of Los Santos, the docks of San Fierro, the small town Dillimore.
- **Ask the others**: whoever starts the fight chooses, it need not be the host. The others join with **Y** or say no with **N** (the same buttons as for the races).

Everybody is brought there, two or three players 40 to 60 m from each other, more of them further apart, with fists closer. After 3, 2, 1 it begins. Who gets somebody gets a point; going down
without somebody else's doing costs nothing. Who is down is back after three seconds with all weapons, 35 to 60 m from the nearest opponent and out of their sight where that is possible. For two
seconds nobody can hurt them, or until they shoot: they read *Protected*, the others see their name grey and blinking with a shield. There is no hospital and no bill. The list on the right shows who
has how many.

- Those who fight can hurt each other whatever the host's rule says, and nobody else can hurt them or be hurt by them. Afterwards the rules are as before.
- Falls, fire and your own grenades do not hurt in a fight. The trainer, god mode and cheat codes are off, there is no police, and your streets are empty.
- Everybody is equally strong too: muscle, stamina, driving and the skill with weapons are the same as in free roam's *Same for everyone*. Only for the length of the fight.
- **What you had comes back**: weapons, bullets, money, health, place, car. At the end, when you leave, and when the connection ends. The game cannot be saved meanwhile, so if you close the game or it
  crashes, your last save is as it was.
- Who comes into the game later, or said no, can still join: *Join a fight that goes on*. They begin with no points.
- Somebody leaving does not end it, not even the one who started it. When the host ends the multiplayer game, the fight is over too.

At the end everybody sees the table; **Y** asks all for another round. Not during a mission, and not inside a building.

## Other games

*Race, fight and more* lists every other game that is built in below *Race each other* and *Fight each other*, with how many can play it.
Whoever starts one chooses in its menu and asks the others. They join with **Y** or say no with **N**, by tap on a phone. One game at a time: while a race, a fight or another game goes on, no
second one begins for the same player. You get your place, car, weapons, money and health back afterwards. Who comes later can still join. If the one who started it leaves, it goes on.

Everybody needs the same version of a game. If not, both players read it in a sentence, and the others play without them.

- **Capture the flag**: two teams, two bases, a flag each. Touch the other team's flag, bring it to your base while your own flag is there. First to 3 points (or 1, 5), or 10 minutes (5, 15).
  Where you stand, or in Los Santos, San Fierro or Las Venturas. Everybody is on foot. All rules: [`modes/capture-the-flag`](../modes/capture-the-flag/README.md).

You can make such a game yourself, and good ones come with the next version: [Make a multiplayer mode](MULTIPLAYER_MODES.md).

## Who can join, who can read it

- **With the join code** (the default) only people who have it get in, and everything after the first greeting is encrypted. Somebody
  on the same Wi-Fi sees that you play, not what, and cannot change or repeat anything.
  Without the code they can still read that a game is there: the host's name, how many play, and how large each message is. Somebody who
  recorded your session and learns the code later can read the recording, so do not post the code.
- **A host knows a player again** by a key made for that host alone ([more](#who-may-join)). It is sent encrypted.
- **With the code off**, anybody who can reach your computer can join while a seat is free, and somebody on the same network can read along.
- **The people you let in** can do what a player can: run into you, take a car from your street, cheat with their own money and health. They
  cannot reach your files, your save, your mods or anything else on your computer. No message can carry a command, a file name or a script;
  each one is a fixed list of numbers, and every number is checked before it is used.
- **Players see each other's network address**: the guests the host's, the host the guests'. Any direct connection works that way.
- Somebody who knows the address can send junk to it. The game limits what it reads and drops what does not fit. A real flood can still
  fill an internet line, as with any other program; end the game then.

No encryption makes a game safe from a mistake in its own code. Play with people you know, and keep the game up to date.

## For modders

Mods see the other players and can talk to the same mod in the other games: the `multiplayer` calls, [MODS.md](MODS.md#multiplayer-06). The example is
[`multiplayer-tag`](../examples/mods/multiplayer-tag), a game of tag in about 60 lines, and
[`multiplayer-race`](../examples/mods/multiplayer-race), street races with invitations, a countdown and results. That one is built into the game, with the fights (see "Races", "Fights"); the folder is for reading and changing.

A whole game for several players is easier: the library in [`modes/lib`](../modes/lib) brings the invitation, teams, points, results and everything around them. See
[Make a multiplayer mode](MULTIPLAYER_MODES.md).

Mods are never sent over the network, and none is switched off. Everybody installs their own; the same ones for everybody is best. When
somebody joins, the two games compare two checksums, and both players read one notice when their mods differ: one is for the houses and roads
(map placements), one for scripts (Lua and CLEO) and for the game data a mod changes (handling, vehicles, weapons, people, traffic, water, the main script). No name
and no file of a mod is sent. Not compared, as no notice would be worth it or it cannot be told cheaply: models, textures, sounds, colours and
texts, the collision of a replaced model, the settings of a mod, and mods changed while you are connected.

| Mod | When the others do not have it |
|---|---|
| looks (textures, models, sounds, interface) | you see it, they see the normal game |
| a vehicle in place of one of the game's | each sees their own version |
| a vehicle added with a new number | they see the game's vehicle it is made from |
| houses and roads | you may stand in a wall that only they have. Both get a message when the map mods differ |
| scripts | work for the one who has them. The time and the weather are always the host's. Both get a message when they differ |

## Without the page

| Who | Switch |
|---|---|
| the host | `SA_NET_HOST=7777` (a free port; `SA_NET_HOST=192.168.1.20:7777` listens on that address only) |
| everybody else | `SA_NET_JOIN=192.168.1.20:7777`, or up to four addresses with commas: each is asked for a few seconds, the one that answers is kept |
| both | `SA_NET_CODE=ABCD2345`: the join code. Without it the game is open to everybody who knows the address |
| the host | `SA_NET_PLAYERS=2` to `8`, 4 without it |
| both | `SA_NET_MEET=https://...`: the meeting point ([Join with the code alone](#join-with-the-code-alone)), `0`: none. `SA_NET_JOIN=meet` with `SA_NET_CODE` looks the code up there and joins (`SA_NET_AUTOJOIN=0`: asks on the Multiplayer page first) |
| host | `SA_NET_OPEN=1`: hidden test runs only: trainer allowed, nobody is asked before somebody joins, unless `sa.ini` says otherwise. `tools/gamectl.py` sets it |
| both | `SA_NET_WAIT=1`: start when the player stands in the world, not at once. The launcher sets it |
| both | `SA_NET_FREEROAM=1`: free roam, with or without the switches above. Unset or 0: the game starts as always |
| both | `SA_NET_STATS=0`: no choice of stats: everybody has their own, also in a fight |
| both | `SA_NET_CREATECJ=0`: free roam without *Create your CJ* |
| both | `SA_NET_CREATE_ALONE=0`: another player at the very spot of your CJ is drawn also while *Create your CJ* is open |
| both | `SA_NET_CALM=0`: the picture of another player goes back to reacting to shots by itself |
| both | `SA_NET_CROUCH=0`: the picture of a player who crouches with the gun up gets up again by itself, as before |
| both | `SA_NET_LOOKS=0`: every player is seen as your own CJ, and the others do not hear how yours looks |
| both | `SA_MODS=0`: this start without any mods, also without the languages you added |

With `SA_NET_WAIT=1` the game waits until the last save is loaded (the game does that by itself) or a new game has begun, and no mission runs;
it says what it waits for, and then hosts or joins once. Leaving the game later does not start it again. If the port is taken, the host gets one of the next three and reads
that the invite has to be sent again. A guest asks for five minutes; without `SA_NET_WAIT` it asks until you leave.

Put the lines into `env.txt` next to `sa.ini` ([how](ENV_OVERRIDES.md)), or set them in a shell. Two copies on one computer, each with a data
folder of its own:

```sh
SA_HOME=/tmp/player1 SA_NET_HOST=127.0.0.1:7777 build/sa /path/to/your/sa.iso
SA_HOME=/tmp/player2 SA_NET_JOIN=127.0.0.1:7777 build/sa /path/to/your/sa.iso
```

`SA_NET_SWEEP=0` searches the network with one question to all only, not address by address as well (no effect on iPhone and iPad, which have no other way).
`SA_NET_FIND_PORT=27777` looks for games at that port and the next three instead of 7777 to 7780, for tests beside a real game.

## Test: two real networks

What one computer cannot show. Both need the same build, with the meeting point's address in it (or `SA_NET_MEET=https://...` in both `env.txt`).

**A** is a computer at home. **B** is a phone on mobile data, or a laptop on the hotspot of a phone that has Wi-Fi off. On B, Wi-Fi to your home and Tailscale are **off**, or the
two find a shorter way and the test proves nothing. Switch Tailscale off on A too.

| | Do | A reads | B reads |
|---|---|---|---|
| 1 | A hosts: *Who can find this game?* > *Friends with my code*, *Continue* the first time | *Friends in other homes: Can join with the code*, within a few seconds | |
| 2 | B: *Join with a code*, the twelve letters | nothing | *Do you want to join this game?*, A's name, 1 of 4 |
| 3 | B: *Join*. A: let B in | within some ten seconds "... wants to join your game"; after the yes B with its sign in the list | *Connecting to your friend's game...*, *Waiting for ... to let you in*, then *You are in* and the ping |
| 4 | Play for five minutes: drive together, shoot, a minute in the pause menu | B moves smoothly | the same |
| 5 | A: press B's name, *Kick* | B is gone | *The host has removed you from the game.* |
| 6 | Change the roles: B hosts, A joins | | |

**When the networks do not allow it**, step 3 shows within about twenty seconds *No direct connection between your two networks. A VPN or a security app such as Kaspersky can cause this: pause it and join again. Otherwise use the same Wi-Fi, or Tailscale on both devices.* on B, and A reads
nothing. That is the right answer for such a pair, not a fault. Do step 6 and try another provider's line before you look for one. With Tailscale on for both, A's invite then works.

| B reads | It means |
|---|---|
| *The meeting point does not answer* | the server is down, the address is wrong, or this network blocks `workers.dev`: open the address in a browser on B, it says `meeting point: ok` |
| *No game with this code is open now* | A has not pressed *Start the game for others*, is not at step 1, the code is mistyped, or older than an hour |
| *The two games are different versions*, or *Your friend has version ...* | not the same build |
| *This code is for ...* | the code belongs to another of the games that share the meeting point, such as Bully |

## How it is built

**Every device runs the whole game, and every person or car is simulated by exactly one device.** There is no server that runs the
world. Sending only button presses, as old strategy games do, cannot work here: the frame rate is free, the streaming depends on the disc and
the memory, and the game's random numbers depend on both. After a minute two games would show two different cities.

**Players.** Your game decides everything about you and tells the others 60 times a second. In their games you are a *ghost*: an ordinary
pedestrian made with the game's own script commands, told to walk, run, aim or stand so that the game animates it, and put every frame where you were
a moment ago. That moment makes the movement smooth: there is nearly always a newer position to move towards. It is as long as the line needs
(`src/net/interp.h`): about 30 ms plus half of how late the last States came. When the line gets worse it grows a little at a time, and shrinks again.

The game's own task for a person who aims or fires stands still. So while a ghost holds a gun up, its legs are told every frame how the player moves
(`sa_net_legs.cpp`): with a rifle or an MP5 the steps forward, back and to the side that the game has for the player, with a pistol or a small SMG the
ordinary walk and run, and steps only to the side and back.

**Shots and crashes** do not wait for that. Every bullet is an event with the place where it ended, and the ghost fires exactly that one
(`sa_net_shots.cpp`); whom it hit is for the shooter's game to say. A car or person you drive into moves in your game at once, by the game's own
physics. Its owner's game gets the push as an event, does the same, and your copy is led back to what the owner says (`sa_net_touch.cpp`).

**The streets.** Two players within 80 m share one traffic. The one with the lower number makes new cars and people, the other's
generators pause. Each car and person belongs to the game that made it; about 15 times a second that game sends the ones near the other
player, who shows copies about 110 ms late on a good line. Up to 56 are sent, the nearest first. Beyond 110 m both make their own again; what is
already there stays visible to the other player up to about 180 m.

With five players or more a game holds at most about 100 people and 90 cars, its own and the copies together (`kMostPeople`, `kMostCars` in
`sa_net_crowd.cpp`). Right after several people joined at one place each of them still has a crowd of their own, and nobody needs eight crowds in
one street: the nearest are shown, and the farthest copy goes when one waits more than 25 m nearer. Up to four players this limit does not exist.

- You shoot a copy: your game tells the owner how much it lost, and the owner decides what happens.
- You get into a copy: it becomes your game's own car, and the old owner removes its one.
- A copy is never told on as one's own, also not in the moment it is being removed: with four players the others would copy the copy.

**Passengers.** A passenger is put into a seat of the driver's ghost car with the game's own command, so doors, camera and radio behave. Leaning out
and shooting is what the game's own drive-by missions use. Every game decides by what the others say which seats are free: the riders name their seat, the driver those
in which the game's own people sit. When more say they sit there than the car has seats (two pressed at once), the one with the highest number gets out
after 0.4 s. The game's own way to a door of another player's car is called off whenever it begins: it would pull the driver's picture out.

**How each player's CJ looks** (`sa_net_look.cpp`). The game has room for one CJ: model 0, put together from his clothes by code that is loaded for that moment. The same code runs once
more for every other look, into a model number and a texture dictionary that nothing else in the game knows, and the ghost gets the result in place, as CJ does in a shop. So hats hide hair and
fat and muscle bend the shapes exactly as in that player's own game. Two who look the same share one. It is built when the player comes near, one at a time, and freed 20 seconds after nobody
needs it, or at once when the session ends. Somebody who changes clothes all the time does not keep the others building: the pause between two builds of
one player grows from 3 seconds to a minute and starts anew after a quiet minute; the last of many changes in a row is still seen after four seconds (`Pace`).

A look is one event of 16 numbers (`sa_net_look_wire.h`): a version, fat, muscle, and 24 bits for each of 18 body parts, made from the names of the piece. The receiver looks them up in its own
game's list of pieces (the shops' price list, only those whose files are there); an unknown one is the plain piece. It is sent when somebody joins, a second after a change, and when a game asks:
one that was in the pause menu may have missed something. The newest one counts. Of one player's looks and questions six at once and one a second are read; when more came, the last look is
asked for a moment later. `SA_NET_LOOKS=0` does none of it.

Building a look is one long step between two frames, as in a shop. The loops over the pixels are ours: three pictures (thin, fat, strong) and a tattoo mixed into one
(`sa_clothes_mix.h`), its colours reduced to a palette (`sa_clothes_colors.h`), and the order of the pixels in the console's memory. That halves the time, for your own CJ too,
with the same bytes in memory afterwards: `tools/clothes_colors_check.py` runs the disc's own code beside them. `SA_CLOTHES_COLORS=0`: the game's own.
On a Mac with an optimised build it is one frame of about 0.1 s for each look (0.2 s before). `net clothes builds` tells what each one cost.

**The radio** (`sa_net_radio.cpp`). The driver's `State` has the station, in the game's own numbers: 1 to 11, 12 off, 0 nothing to share (a police car, a bicycle). A
passenger's game tunes its radio with the game's own command when it plays another one, and never otherwise, so a song does not start over.

**The whole map.** The game counts which parts are open in stat 181. `sa_net_map.cpp` never changes it: it skips the function that sends the police to a
closed part, and removes the two groups of roadblocks with the script's own command. Each player's own game decides when they come back, and
while they are away a save still says that they stand there.

**Free roam** (`src/game/sa_net_freeroam.cpp`) is the disc's own new game. When the main script starts, the one command that launches the
opening mission is changed in memory into a wait of one frame, found by the bytes around it. Everything the script sets up before and after it
stays; the story's scripts are started by the opening mission, so they never run, and nothing has to be blocked. A mod's `main.scm` with
another start begins with its own opening. The card folder is `mc0_freeroam` (with such a mod `mc0_freeroam_scm...`). Control command: `freeroam`.

**Stats** (`sa_net_stats.cpp`). The player's stats are never written. The game asks for them in four functions, and those answer with the common
numbers while the host's choice or a fight is on: `GetFatAndMuscleModifier` (jumping, climbing, blows, sprinting, diving, driving, riding, full
health), `GetWeaponSkill`, `GetBikeRidingSkill`, `FindMaxNumberOfGroupMembers`. Health, armour and four bytes of `CPlayerInfo` are lent in memory
and given back before a save is written, like the dots on the map. The choice is an event from the host (number 14, one value, 0 or 1), sent to
everybody who comes in; from anybody else, or with another value, it is not listened to, and an older game does not know it. Test:
`net stats [own | same]`, `tools/net_stats_check.py`.

**Create your CJ** (`sa_net_create.cpp`) uses the trainer's list of pieces (`sa_wardrobe.h`, the disc's `SHOPPING.DAT`) and the shops' own commands
0784 and 070D, so everything that sends or saves CJ's clothes sees them as bought ones. Fat and muscle are the stats 21 and 23, 0 to 1000 as in the
game. CJ is frozen with all proofs on, under a script's *stand still* so that he can show his back; the camera's view is replaced after the game has made its own. It is F2 and not F5 because a host switches
the trainer off for everybody at the start. Test: `createcj open|close|state|sel N|go|left|right|info|turn DEGREES`; without the screen
`createcj wear P0,P1,...,P17 [FAT MUSCLE]`: one number for each body part, as `info` gives them after `look=` (-1: nothing, -2: as it is); hidden runs have
`SA_NET_CREATECJ=0` unless a check asks (`tools/gamectl.py`).

**Missions** are held back (in a story save) by the game's own "a mission is running" flag. It is taken back, with the dots on the map, right before a save
is written, so a save made while you play together is like any other.

Guests talk to the host only; the host passes their states on.

| File | What is in it |
|---|---|
| `net_players.h`, `net_players.cpp` | GTA Stories: the others as people and cars of the game, riding along, dots, time, weather, missions that wait |
| `net_fight.h`, `net_fight.cpp` | GTA Stories: shots that are seen and heard, blows between players, who got whom |
| `net_things.h`, `net_things.cpp` | GTA Stories: grenades, Molotovs, tear gas, rockets, explosions and flames of the others, with San Andreas' messages |
| `net_pose.h`, `net_pose.cpp` | GTA Stories: how the others aim and jump |
| `net_names.h`, `net_names.cpp`, `net_names_view.cpp` | GTA Stories: the names over the others' heads |
| [`src/net/hits.h`](../src/net/hits.h) | hit, killed and shot, packed and checked, and what is kept of a repeated message, with San Andreas' numbers; used by GTA Stories |
| [`src/net/protocol.h`](../src/net/protocol.h) | every message, byte by byte, and all the checks. The one place that says what is on the wire |
| [`src/net/seal.h`](../src/net/seal.h) | the encryption |
| [`src/net/interp.h`](../src/net/interp.h) | turns the states that arrive into a smooth path: carried on for up to 250 ms when nothing comes, a jump when two states are over 30 m apart |
| [`src/net/udp.h`](../src/net/udp.h), `udp.cpp` | the UDP socket (Windows, macOS, Linux, Android, iOS) and the artificial bad line for tests |
| [`src/net/session.h`](../src/net/session.h), `session.cpp` | host, join, seats, keep-alive, timeouts, looking for a lost host, limits, messages that always arrive. Knows nothing about the game |
| [`src/net/vote.h`](../src/net/vote.h) | a vote to kick: who may start one, who counts, when it is over |
| [`src/net/meet.h`](../src/net/meet.h), `meet.cpp` | friends on the internet: the own address (STUN), the [meeting point](../server/meeting/README.md), the first packets through both routers. Its address: `src/net/meet_address.h`; the games that share it, each with a section: `meet_games.h` |
| [`src/net/invite.h`](../src/net/invite.h) | the invite's text, written and read; the launcher uses the same |
| [`src/net/finder.h`](../src/net/finder.h), `finder.cpp` | looks for games in the home network while the page is open |
| [`src/game/sa_net.h`](../src/game/sa_net.h), `sa_net.cpp` | the game's side: you, the ghosts, riding along, names, dots, time, weather, the `net` command |
| [`src/game/sa_net_crowd.h`](../src/game/sa_net_crowd.h), `sa_net_crowd.cpp` | the shared streets |
| [`src/game/sa_net_legs.h`](../src/game/sa_net_legs.h), `sa_net_legs.cpp` | the legs of a ghost that aims or fires while it moves |
| [`src/game/sa_net_look.h`](../src/game/sa_net_look.h), `sa_net_look.cpp`, [`sa_net_look_wire.h`](../src/game/sa_net_look_wire.h) | the others' clothes, hair, tattoos and build; the message and its checks |
| [`src/game/sa_net_radio.h`](../src/game/sa_net_radio.h), `sa_net_radio.cpp` | the driver's station for everybody in the car |
| [`src/game/sa_net_map.h`](../src/game/sa_net_map.h), `sa_net_map.cpp` | the rule *Whole map open*: no police and no roadblocks in closed parts |
| [`src/game/sa_net_stats.h`](../src/game/sa_net_stats.h), `sa_net_stats.cpp`, `sa_net_stats_core.h` | free roam's *Stats: same for everyone*, and equal fights |
| [`src/game/sa_net_create.h`](../src/game/sa_net_create.h), `sa_net_create.cpp`, `sa_net_create_core.h` | free roam's *Create your CJ* |
| [`src/core/net/multiplayer_page.h`](../src/core/net/multiplayer_page.h), `multiplayer_page.cpp` | the page (shared with Bully) |
| [`src/core/net/name_tags.h`](../src/core/net/name_tags.h), `name_tags.cpp` | how the names over the heads are written (shared with Bully) |
| [`src/core/net/play.h`](../src/core/net/play.h), `play.cpp` | hosting, joining, codes, the meeting point, the `net` command; shared with Bully, which answers through `core::host::net` (`net.cpp`), and with GTA Stories, each city for itself (`stories_net.h`) |
| [`src/core/net/rules`](../src/core/net/rules) | the rules of races and fights, in Lua: who takes part, the countdown, checkpoints, points, the table. The same files in both games |
| [`src/core/net/match.h`](../src/core/net/match.h), `match.cpp` | runs those rules for a game without mod scripts (Bully); San Andreas' races are a mod and load them as `lib/race`, `lib/fight`, `lib/track` |

There is no extra thread. The session is served once a frame on the game's thread, and from the window's loop while the game
stands (pause menu, loading). With multiplayer off that is one read of a flag per frame, and no socket exists.

### What waits during a pause

A game that stands takes no messages; the session keeps them, up to 8192 (`sa_net::Limits::keep`). San Andreas sorts them in `src/game/sa_net_keep.h`, and gets them all in
the first frames afterwards, each with the time it came:

| Kind | Messages |
|---|---|
| every one, in order | a car was taken, a street car blew up, a thing blew up or is gone, everything mods, races and fights say, and any number that is not in the list |
| the newest | how a player looks, the host's choice of stats, the sum of the map mods, "X got Y" (of each player); where a satchel lies and what it sticks to (of each satchel); "your car blew up" |
| none older than a second | damage, shots, pushes, a rocket's way, grenades and rockets in flight |

A car that blew up meanwhile becomes a wreck without a blast or a fire (`boom::wreckQuietly`), and whoever sat in it is put beside it first. While a script gets a late
message, `game.ms()` and `game.clock()` answer with the time it came: a race's "go" counts from there. A new message needs a line in `sa_net_keep.h` when it only says how
something is now, or is over after a moment. `tools/net_keep_check.py` plays three minutes' pause of a guest and of the host with three players on a bad line.

### Thrown and fired things

Rockets, heat seekers, grenades, tear gas, Molotovs and satchels (`src/game/sa_net_boom.cpp`, the messages in `src/net/things.h`). The game of whoever throws one has the
real thing. It tells the others where it starts and how fast, and they fly a copy of it. A copy never explodes by itself: the thrower's game says when and where, and
this message is repeated until it has arrived. The explosion shown in the other games has its picture, its sound and its fire, but hurts and pushes nothing. What it costs is
worked out in the thrower's game alone, by the rules that bullets follow, so players are hurt only when the host lets them hurt each other.
Tear gas and the fire of a Molotov are the exception: everybody sees them, but they hurt only the thrower and the persons of the thrower's game, also when players may
hurt each other. Tear gas leaves persons made by a script alone, and that is what the copies of players are; why the fire spares them has not been found out.

A satchel also says what it sticks to, and again every five seconds for whoever comes later. In the other games it is not a satchel for the game, so their detonator
leaves it alone. When its owner leaves or goes far away, the copies go too; when the owner loads another game, after 17 seconds.

### Starting something together

Bully asks before a mission: "NAME wants to start MISSION." with *Join* and *Not now*. The rules are game-neutral ([`src/net/gather.h`](../src/net/gather.h), tests in
`tests/net`), the card is [`src/ui/ask_card.h`](../src/ui/ask_card.h) (an `Ask` with an `owner`), Bully's side is `net_ask.cpp`.

- The host's game keeps the question and tells everybody how it stands; the messages may arrive in any order, a newer stamp wins.
- It runs 20 seconds. All have answered, or the starter pressed *Start now*: it goes. Nobody answered: it starts for the starter alone.
- What a guest asks for runs in the host's game, so without the host's yes nothing starts. *Start now* waits for that yes.
- Who leaves is no longer waited for; when the starter leaves the question is over. Who sits in a menu or a film is not asked.
- One question at a time. A guest who asks again too soon, or whose mission this game does not know or have open, is told so and no card appears.
- On the wire a mission is a number; its name is always taken from the own game's list.
- Somebody whose game doesn't have the mission (the Scholarship Edition's, or a mod's) gets no card. The host reads who it is, and that player reads that a mission
  was started which their game doesn't have.
- *Ask before missions* (F2 > Gameplay, and the Multiplayer page) is the host's for everybody: ask, everybody joins, never.

### Free roam in Bully: moves, clothes, hits

You see the others punch, grab, jump, crouch, fall and aim (who hides in a bin or a locker is not to be seen), in their own clothes and hair, with what they hold and throw. *Players can hurt each other* on the Multiplayer page
is the host's choice and off at first. While it is on, the victim's own game works out what a hit costs, and being knocked out sends that player alone to the infirmary.
It counts in both directions, also in a mission that is played together, by hand, with a weapon and with what is thrown. While it is off none of these takes
health. Nobody can be hurt in a menu or a film, and who plays a mission alone neither hurts the others nor is hurt by them.

- Moves, clothes and weapons travel as numbers; a number the other game does not know is not shown (`net_moves.cpp`).
- Clothes of the Scholarship Edition that the other game does not have are left out: that place shows what its own player wears there.
- *Share people and cars* (Host a game, on at the start) is the host's choice before the game starts and holds until it ends. Off, every game has its own people and cars. On, the next four points hold.
- Everybody near one another sees the same people of the school and the town, at the same places and doing the same. Near the host it is always the host's game that makes
  them; players together without the host have those of the one who has been in the game longest (the lowest number). When two groups meet, both crowds stay and are seen by all.
- Cars, bicycles, parked ones and who rides them go the same way. A bicycle you get on is yours from then on, whoever's game made it: there is one, and everybody sees you on it. When
  two get on at the same moment, one of them gets off again. Triangle beside somebody who rides pulls him off, also when he belongs to another's game: he falls in both, and the bicycle is yours.
  Where an empty car of your game stands in the very place of one of the host's, yours goes.
  In a mission you play together its vehicles are seen by all who take part. A friend may ride one like it; the host's own stays where the mission needs it. For tests `BULLY_NET_TRAFFIC=0`: every game its own cars and bicycles (`net_traffic.cpp`).
- Whom you hit, hold or lock on to, and a prefect who comes after you, belongs to your own game until it is calm again, so a fight or a catch does not wait for the line.
- Who stands somewhere for the story (made by the game's scripts) is still each game's own. The Multiplayer part of it is `net_people.cpp`; for tests `BULLY_NET_PEOPLE=0` or `1`
  is above the host's choice, for people and cars. With somebody whose game is older each keeps their own.
- What Bully shares and what not yet, for players: [Playing together in Bully](https://github.com/batinium/bully-ps2-recompiled/blob/main/games/bully/docs/MULTIPLAYER.md).

### Races and fights in Bully

F2 > Multiplayer > *Race, fight and more*, while others are in the game: bicycle races on the game's own courses, a race to a place you choose, kart races, a fist fight in
rounds, snowball and egg fights. Choose the course, the bicycle, the laps or the goal, then *Ask the others*: they get a card with *Join* and *Not now*. It starts when all
have answered or when you press *Start now*. Everybody is brought to the start, and back to where they were at the end. Whoever loses the bicycle gets a new one at the
last checkpoint. The maker is asked for another round. *Arcade scores* lists everybody's points at Monkey Fling, Nut Shots and ConSumo.

The rules are the same files as San Andreas' ([`src/core/net/rules`](../src/core/net/rules)); Bully's side is `net_games.cpp`. A course's points travel in the
invitation, so nothing of the disc is in the program. Everybody's own game decides about its own player: it says "I passed checkpoint 5" or "I am down, and this one did it".

### The protocol in short

Version 9 (`Hello` carries the player's key and name for the host's door, `Challenge` the host's number). UDP, one message per datagram, little endian, nothing longer than 1200 bytes.

1. The guest sends `Hello` with the protocol number and the game's version.
2. The host answers `Challenge`: a cookie made from the guest's address and a secret, and a salt. It remembers nothing, so forged
   sender addresses cost it next to nothing. The salt is made of the code and a secret of this installation, so it stays the same: many
   different answers would help a stranger to try out codes.
3. Both make a key from the join code and the salt (PBKDF2-HMAC-SHA256, 20000 rounds). The guest repeats `Hello` with the cookie and a proof that it has
   the key, and its name and player key, encrypted. The host answers `Welcome` with a seat, a token and its own proof, or `Refuse` with the reason.
4. From then on every datagram is encrypted with ChaCha20-Poly1305, with a key of its own for each guest and direction and a counter that
   makes a repeated one worthless.

| Message | How often | What |
|---|---|---|
| `State` | 60 a second | where a player is and what they do |
| `Crowd` | 15 a second, when streets are shared | cars and people near the other player |
| `Ping`, `Pong` | once a second | the names, the host's clock and weather, the delay |
| `Event`, `EventAck` | when something happens | numbered and repeated until confirmed, the first time after 35 ms: shots, pushes, damage, thrown things and their explosions, a taken car, a mod's message. The game's own do not wait for a lost one before them |
| `Leave` | at the end | three times, as nobody confirms it. 10 seconds of silence: the host frees the seat, the guest starts again at step 1, for five minutes |

A `State` with everything around it is about 132 bytes, so a player sends about 8 kB/s (4 kB/s before protocol 7). The streets add up to 35 kB/s for each player who is connected.

Guests talk to the host only, which passes everything on, so its upload grows with the square of the players. Measured by
`tools/net_check.py` with everybody close together, the 28 bytes of UDP and IP around each datagram included; the street is one of 40 cars
and people that the host looks after:

| players | upload of the host | with the street |
|---|---|---|
| 2 | 8 kB/s | 33 kB/s (0.3 Mbit/s) |
| 3 | 32 kB/s | 82 kB/s (0.7 Mbit/s) |
| 4 | 72 kB/s | 146 kB/s (1.2 Mbit/s) |
| 5 | 127 kB/s | 227 kB/s (1.8 Mbit/s) |
| 6 | 198 kB/s | 323 kB/s (2.6 Mbit/s) |
| 7 | 285 kB/s | 434 kB/s (3.5 Mbit/s) |
| 8 | 387 kB/s | 566 kB/s (4.5 Mbit/s) |

More than one player with a street of their own near the others adds to that. Less is sent to a guest who is far away: every fourth `State`
of a player more than 300 m off (only the dot on the map is seen of them), and no cars and people more than 250 m off.

### Rules for what comes in

A datagram is hostile until every byte has been checked. Please keep it that way:

- `decodeMessage()` is the only way in. It checks length, protocol, type, player number, model, weapon, flags, and that every float is
  finite and inside the world. A message is used whole or dropped whole.
- The host takes a state only from the seat it belongs to.
- There are limits per guest, for all strangers together, and per frame. The game has its own for what costs it time: shots, thrown things, notices, and how many cars and people of one player it knows.
- The seal proves that the sender knows the code, not that it is this game. `tools/net_fuzz_check.py` plays the player with a changed game.
- Nothing that arrives is an address, a script or a command. The only text is a player's name: 15 letters, digits, spaces and
  `. _ -`, drawn and nothing else. One exception, Bully's missions together (`net_things.cpp`): a guest who takes part repeats what the host's mission did to doors and props,
  from a fixed list of sixteen of the game's functions, and some of them take a name out of the disc's own archives (23 letters, digits and `_ . -`; no folder, never a file of the computer).
- A message that lasts (`sendEvent`) reaches everybody or nobody. A guest who confirms none for three seconds while 512 of one player wait counts as a cut line, so that nobody can hold up the others.
- Each guest has a share of their own: 150 States and 200 messages a second (`src/net/session.cpp`). A message too many is not confirmed, so it comes again a moment later. What the players say waits apart for each of
  them and goes out in turns: a guest who talks without end delays only their own words. Counted in play, the most of one guest: 74 States and 26 messages in San Andreas, 61 and 12 in Bully; `net` shows the highest second of a session (`most=`).
- Who only pauses is not such a guest: the session goes on taking messages for a game that stands (16384, 8192 of one player, then it is a flood), and tidies them by what the game says of each (`Limits::keep`): every one,
  only the newest of its kind, or none older than a second. A game that says nothing gets all of them. `ModEvent::came` is when a message arrived; clocks and limits count from there, not from when it was taken.
- A `State` says how much health and armour its player has, and what full health is for them. That is only shown (the bar over the player you aim at, the colour of the lock-on marker): the copy of a player
  in this game has a health of its own, so that it can be hit, and nothing is worked out from either.
- A packet never sets a player's health. It can report a hit, which counts only when the host lets players hurt each other. A mod gets numbers, and only for events it asked for.
- What is said about a street car goes to whoever looks after it. Once a player sits in that car it is theirs, and the same rules hold as for a hit on a player (`src/game/sa_net_crowd_rules.h`).
- An invitation to a mode is answered a few times a minute for each player, and after one that was refused or taken back the next has to wait: 5 seconds after the second one, up to 5 minutes. The same for races and fights (`src/core/net/rules/calm.lua`).
- What another player's game says has blown up is seen and heard here. It hurts this player and their car only when that player may hurt them: the host's rule, or a fight with them. Otherwise nobody near it is hurt by it
  in this game, who sits in it stands beside it, and the wreck does not burn on. What a blast does to the cars and people of the streets is worked out once, in the game that made it, like a shot. More than 16 at once, then 4 a second, are not shown.
- A thing somebody throws starts at their hand and stays within 400 m of them, and a car's colours are numbers of the game's table.
- What another player can bring about in the log is one line a minute for each player, with the number of those left out (`src/util/seldom.h`).
- The log names player numbers, never addresses. Problem reports show that `SA_NET_HOST`, `SA_NET_JOIN` and `SA_NET_CODE` are set, not their
  values, and leave out the join codes, the address and the name that `sa.ini` keeps (`net.*`). Settings profiles leave out all of `net.*`.

## Limits of the game's code

The console game has room for two players. These are the places that stand in the way; the addresses are those of the one supported
disc (`SLUS_209.46`, v1.03). Look up more with `python3 tools/guestfn.py` and `tools/guestfield.py`.

| What | Where | Why it matters |
|---|---|---|
| two player records | `CWorld::Players`, `0x7095D0`, 2 x `0x1BC` bytes | a third "real" player has no record: ghosts are pedestrians instead |
| two pads | `CPad::Pads`, `0x700B40` | the same for input |
| who is the player | `FindPlayerPed`, `0x264040`, called from 677 places | most code asks for player 0; enemies, police and missions look at that one |
| the second player must stay close | `0x2A0410`: a message at 85 m, the end of co-op at 100 m | a reason not to build on the couch co-op player |
| one camera | `0x6FE530` | the world is loaded around one place: fine here, as everybody has their own game |
| one interior at a time | `CGame::currArea`, `0x66B868` | players in different interiors cannot be shown to each other |
| room for people and cars | pools at `0x66B918` and `0x66B91C`, 140 each by default, up to 220 | the shared cars and people have to fit in: copies leave 9 cars and 12 people free, and with little room only the near ones are made (`roomcars`, `roompeople` in `net`) |
| who points at whom | `CReferences`, 2250 places, its free list at `0x66BFBC` | every pointer to a person or car is registered there, so that it is cleared when that one is deleted. A person alone takes up to 17 places for the people around him and 17 for the cars. With about 110 people in one street it was full, the game said nothing, and it stopped at a deleted person. It has 14250 places now (`references=used/most/size` in `limits`) |
| kinds of vehicles that are loaded | a pool of 20, `$gp+0x9C4` | the streets fill 12 to 16 of it, every player in another car takes one more. When it was full, the model loader wrote to address 0 and the game stood still. 256 places now (`SA_LIMITS_VEHKINDS=0`: 20) |
| what people notice | the pool of events, `$gp+0x844` | one event for everybody in the street takes a place per person; the game does not look whether there was one. 2800 places (400 before), enough for a full list of each of 140 people |

## Open tasks

Each can be a pull request of its own; say in an issue which one you take.

1. **Try it on real devices** (small). More kinds of devices, Wi-Fi with losses, eight people, hours of play. A real iPhone or iPad,
   a Steam Deck and a Linux computer come first ([what has been tried](#not-there-yet)). Apple lets an iPhone neither ask all devices at once nor hear such a question, so every system also asks
   the addresses of its network one by one; that has not been tried with a real iPhone. Some Wi-Fi routers block the search; *Join by address* is for those.
2. **The walk of a heavy or strong CJ** (small). The look is there (`sa_net_look.cpp`), the walk is always the ordinary one.
3. **Swim, climb, fight** (medium). More flags in `State`, the matching tasks in `animateGhost()`.
4. **Better cars** (medium). Steering, doors, visible damage.
5. **Hurting each other** (small). It works like this: `hurtGhost()` in `sa_net.cpp` sees what a friend's copy lost, asks the game whether this player
   did it, and sends an `Event`; the friend's game takes it in `takeHit()`. Missing: which weapon it was, a score, teams.
6. **Chat** (medium). The first longer text on the wire: length, letters, how often, and a way to mute somebody.
7. **Police together** (large). Whose crime it was, and who is chased.
8. **The host's progress** (large). Guests get the host's world state (what is unlocked, which pickups are gone) without their own save being
   touched. No files over the network: a checked list of values.
9. **Missions** (very large). Only the host's script runs; guests are extra people in it. Start with one simple mission and a list of which
   commands ask for "the player".
10. **Android, when the app targets version 37** (small). From then on the local network needs the permission `ACCESS_LOCAL_NETWORK`; today's target does not.

## Tests

```sh
node server/meeting/test.mjs       # the meeting point's rules, its limits, hostile requests
python3 tools/net_meet_check.py    # under a minute, no game: two players and the real server code, made-up routers of every kind, a server that is down, slow or lies
python3 tools/net_check.py          # seconds, no game: packets, broken packets, the encryption, whole sessions on 127.0.0.1, a bad line, a flood
python3 tools/net_stats_check.py    # seconds, no game: free roam's common stats, lent and given back
python3 tools/net_create_check.py   # seconds, no game: "Create your CJ"
python3 tools/net_fuzz_check.py     # a hostile player who knows the code, 20 seconds; --seconds 1800 after a change of src/net
python3 tools/stories_net_check.py    # GTA Stories' side: script calls and reads against an invented memory, seconds
python3 tools/net_parts_fuzz_check.py # the same for races, fights, "NAME wants to start X", the lent world (Bully) and how a CJ looks, a minute

# real games without a window; they need your disc and a build
python3 tools/net_echo_check.py --exe build/sa --iso /path/to/your/sa.iso --data EMPTY_FOLDER
python3 tools/net_play_check.py --exe build/sa --iso /path/to/your/sa.iso --data EMPTY_FOLDER --shots PICTURES
python3 tools/net_reach_check.py --exe build/sa --iso /path/to/your/sa.iso --data EMPTY_FOLDER --shots PICTURES
python3 tools/net_meet_live_check.py --exe build/sa --iso /path/to/your/sa.iso --data EMPTY_FOLDER
python3 tools/net_names_check.py --exe build/sa --iso /path/to/your/sa.iso --data EMPTY_FOLDER --modes cap30 cap60 free interp
python3 tools/net_wait_check.py --exe build/sa --iso /path/to/your/sa.iso --data EMPTY_FOLDER
python3 tools/net_phone_check.py --exe build/sa --iso /path/to/your/sa.iso --data EMPTY_FOLDER --shots PICTURES
python3 tools/net_freeroam_check.py --exe build/sa --iso /path/to/your/sa.iso --data EMPTY_FOLDER --minutes 10
python3 tools/net_freeroam_stats_check.py --exe build/sa --iso /path/to/your/sa.iso --data EMPTY_FOLDER
python3 tools/net_createcj_check.py --exe build/sa --iso /path/to/your/sa.iso --data EMPTY_FOLDER --shots PICTURES
python3 tools/net_hard_check.py --exe build/sa --iso /path/to/your/sa.iso --data EMPTY_FOLDER
python3 tools/net_feel_check.py --exe build/sa --iso /path/to/your/sa.iso --data EMPTY_FOLDER --link 25 5 1
python3 tools/net_guard_check.py --exe build/sa --iso /path/to/your/sa.iso --data EMPTY_FOLDER
python3 tools/net_bullets_check.py --exe build/sa --iso /path/to/your/sa.iso --data EMPTY_FOLDER
python3 tools/net_seats_check.py --exe build/sa --iso /path/to/your/sa.iso --data EMPTY_FOLDER --link 25 5 1
python3 tools/net_boom_check.py --exe build/sa --iso /path/to/your/sa.iso --data EMPTY_FOLDER --link 25 5 1
python3 tools/net_look_check.py --exe build/sa --iso /path/to/your/sa.iso --data EMPTY_FOLDER --shots PICTURES
python3 tools/net_legs_check.py --exe build/sa --iso /path/to/your/sa.iso --data EMPTY_FOLDER --shots PICTURES
python3 tools/net_soak_check.py --exe build/sa --iso /path/to/your/sa.iso --data EMPTY_FOLDER --minutes 20
python3 tools/net_live_check.py --exe build/sa --iso /path/to/your/sa.iso --data EMPTY_FOLDER --link 50 20 5
```

`net_echo_check.py` runs four games: one player gets out of and into a car, and every game must hold exactly one of it.

`net_play_check.py` does what players do: host on the page, find the game, a wrong code, the right one, time and weather, the streets, a ride, a
drive-by, far apart and back, a third player.

`net_reach_check.py` is the guest whom nobody answers: a port that swallows everything and then opens, *Check connection* with a host that is there, full, of another
version, silent or gone, and a wrong code. It stays away from port 7777, so it can run beside a real game.

`net_hard_check.py` tries what goes wrong easily: vehicles without a seat for a friend, the game's own way into a friend's car, two players at the same car, boats, aircraft, swimming, an
explosion, deaths, the pause menu, loading a save, houses, a shop, a part of the map that is closed in the guest's story, a host who stops, a line that is cut. It also works with a game on another computer (its first lines say how).

`net_feel_check.py` measures how it feels, from both games' notes of every frame (`net trace FILE`): where a passenger's bullets go, how soon a car or person
that is hit moves, the camera after the free aim, and how long everything a player does takes to the other screen. Bully has its own, `net_feel_check.py`
(walking, jumping, blows, throwing, bicycles, a mission's card and goal); with `--quick 12` (many values, also over 40 and 100 ms) or `--rounds 3` it switches the late placing and the answers between pictures
off and on in turn in one pair of games. Compare only numbers of the same run: a busy computer adds a picture or more to each.

`net_harm_check.py` counts what a passenger's bullets cost a car, a person and another player, bullet by bullet, in the game each of them belongs to;
the driver's own bullets, with and without a session, are the measure.

`net_boom_check.py` uses rockets, heat seekers, grenades, tear gas, Molotovs and satchels, on the empty runway, between cars and persons of both players and against
the other player: the thing and its explosion must be there once in each game, at the same place, and cost everybody their health once (tear gas and the fire of a Molotov:
only the thrower's side, see above). A satchel rides on the
other player's car, and only its owner's detonator may blow it up.

`net_guard_check.py` checks with two games that hits and explosions of another player follow the host's rule, with *Players can hurt each other* off and on, and that what blew up
during a pause is a wreck afterwards, without an explosion.

`net_bullets_check.py` starts two new games for every session and lets each player shoot the other: every hit must reach the other game and cost health, the picture of a
player must stand as that player does, and with the rule off nobody is hurt. With `--life` the players also crouch, jump, roll, aim and fire, change clothes,
die and load a save in between: the picture must follow within a second, and bullets must hurt each time.

`net_seats_check.py` has more friends than seats, with three games: a full car at each door, the last seat for two at once, whoever gets out or leaves the
game, a seat that one of the game's own people has. And the radio: the passengers have the driver's station, and nothing starts over when nothing changes.

`net_leave_check.py` ends the game while the guest rides, drives, gets in or out, sails or dies, twenty times: both players must still stand or sit there
afterwards, and no model may stay in memory for them.

`net_pile_check.py` stands the host's car against parked ones, a wall and on a slope: untouched it must not move, and after the guest has driven into it,
from each side, it must soon lie still at the same place in both games. Whoever dies while a car knocks them over must be dead in both games at once.

`net_legs_check.py` lets the guest aim and fire four guns while walking in every direction, and compares the animations that run on that person in both games.

`net_look_check.py` gives every player other clothes, hair, tattoos and another build and asks the other game whether exactly that is worn there: after a change, in a car, in water, after a
death, a pause, a skin, a new start of the session. Then 300 looks one after another: memory, and the longest frame. `--three` adds a third player. `--free` is about free roam: a CJ made
with `createcj wear`, one made while playing alone, a player who has the row off, and a guest whose game knows no looks.

`net_soak_check.py` lets four games do random things on a bad line and asks after every round whether all still run and everybody is seen where they are.

`net_names_check.py` reads off the pictures whether each name sits over its head: standing, running, with the camera turning, in a car. Needs numpy. With `--slow` the
computer is too slow for the game.

`net_meet_live_check.py` goes through "Join with the code alone" and "Who may join" on the page, with the server on the same computer.
`net_wait_check.py` starts a host and a guest the way the launcher does (`SA_NET_WAIT`), copies and pastes the invite, kills the host's game, starts it
again and waits for the guest to come back. `--new-game` checks that nothing starts before the first mission is over.
`--free-roam` mixes free roam and story saves, and makes sure that a start without multiplayer is as it always was.

`mp_button_check.py` plays the page and the touch button to it with one game and a stand-in for the friend. `net_phone_check.py` goes through the page without a keyboard: the host is a window in a phone's shape that only fingers touch, the guest has only a
controller. Then the host's game stands still, as when another app is in front, and is put to sleep.

`net_live_check.py` measures how exact the movement is. `--link DELAY JITTER LOSS` makes every datagram 50 to 70 ms late and loses 5 %. It prints
how far each ghost is from the path the player took (0.03 m or less on average on a quiet computer) and from where the player is now: what
the way and the moment that keeps it smooth cost. Run it on a computer that is not busy.

In a running game with the control channel, the command `net` shows the session and everybody's position, `net map` what is open, `net clothes` how everybody looks, `net link 50 20 5` makes the
line bad, and `net away 20` leaves the session alone for 20 seconds, as a phone does with another app in front.

## A pull request needs

- What [Contributing](../CONTRIBUTING.md) asks of every change, and `net_check.py` green. A new message or field: a test that it survives the round trip, and that
  cut-off, random and out-of-range versions are dropped.
- A new `kProtocol` when anything on the wire changes.
- With multiplayer off: no socket, no thread, nothing different.
- The numbers of `net_live_check.py` when the change touches movement. Say on which systems you tried it.
- Your own code. Other projects have solved many of these problems, and reading how they are designed helps:
  [MTA:SA](https://github.com/multitheftauto/mtasa-blue) (GPL-3.0), [open.mp](https://github.com/openmultiplayer/open.mp) (MPL-2.0),
  [CoopAndreas](https://github.com/Tornamic/CoopAndreas) (GPL-3.0), [SA:COOP](https://github.com/Karimov-Akbar/sa-coop) (MIT). They are made for the PC game, so their
  addresses and structures do not fit here, and nothing in this repository is taken from them. Do not bring code from leaked sources, or
  from a project whose licence does not allow it; if you do use code whose licence fits, name the source and keep its notice.
