# Chat commands

Press [ln] to open chat; `/` is the [÷] key in 123 mode. A line starting with
`/` never reaches the chat. NAME is a callsign or an account id. TIME is `30m`
(or `30`), `2h`, `7d` or `1w`; without one it is for good.

The same commands work on the PDA (/pda on the website), in Comms, for a pilot
who is signed in there. No ship is needed.

# Basic Commands (available to all)

- **/help [command]** [PRIV] Lists the commands you may use.
- **/id** [PRIV] Returns your own account id.
- **/who** [PRIV] Lists who is online.
- **/msg NAME TEXT** [PRIV] Sends a message privately to another player who is online.
- **/spar NAME** [PRIV] Asks another player for a dogfight. They have 2 minutes to answer. Neither ship keeps any damage from it: when one is destroyed, that player respawns and both get ship and cargo back as they were.
- **/spar accept** [PRIV] Accepts. The other player's autopilot then brings them to you, and the fight begins at 10 km.
- **/spar reject** [PRIV] Declines, takes your own request back, or calls off a dogfight that was accepted or has begun.

# Admin Commands

Admins are the account ids in the server's `EXPANCE_ADMINS` setting.

- **/id NAME** [PRIV] Returns the account id for the given callsign.
- **/say TEXT** [PUB] Broadcasts a message to the entire server and Web.
- **/kick NAME [TIME]** [PRIV] Disconnects the player. With a time, they can't come back until it is over.
- **/ban NAME [TIME]** [PRIV] Bans the account, whatever callsign it uses.
- **/ip-ban NAME [TIME]** [PRIV] Bans the address they play from, in the game and in web chat.
- **/mute NAME [TIME]**, **/unmute NAME** [PRIV] Stops (or allows again) their chat and /msg.
- **/pardon NAME** [PRIV] Ends their kick, ban and IP ban.
- **/bans** [PRIV] Lists everyone kicked, banned or muted.
- **/grant NAME credits N** [PRIV] Example: /grant acagliano credits 1000. N may be negative.
- **/grant NAME points diplomacy|combat|stealth N** [PRIV] Example: /grant acagliano points diplomacy 1. N may be negative.
- **/grant NAME material steel|titanium|durasteel|electrum|ore N** [PRIV] Example: /grant acagliano material titanium 5. They must be flying or docked, with room in the hold.
- **/grant NAME tech ID** [PRIV] Unlocks a blueprint: 24 Advanced drive, 25 Corona drive, 26 Solar pulse, 27 Cloaking device, 28 Slipstream drive, 30 QI Drive (the name works too).
- **/webchat on|off** [PRIV] Opens or closes the website's chat box, until the next restart.
- **/webchat unblock** <handle or address> [PRIV] Ends a web visitor's spam block (/bans lists them).
- **/expand**, **/expand cancel** [PRIV] Opens one more ring of sectors around the map (at most 9) at the next restart, or takes that back.
- **/invasion** [PRIV] Tells where the invasion stands. **/invasion start** [PUB] begins the week's countdown without the Relic's boss, **/invasion cancel** [PUB] calls it off, **/invasion open** [PUB] opens ring 10 at once (for good). The map must have 9 rings. After the victory, **cancel** stops the month's clock to the reset, and **start** begins that month again.
- **/vidgennow** [PRIV] Makes the battle films waiting for the nightly restart now, while the game stays open. You are told when they are done.
- **/restart [MINUTES]**, **/restart cancel** [PUB] Warns everyone, saves, and restarts (default: 1 minute).

[PRIV] Server confirms response or carries out the action in private message.
[PUB] Confirmation or action is broadcast.
