# wanted-lock

F1 locks the wanted level where it is (switch it on at zero for "never wanted"). It reacts to the `wanted_change` event, which
the API checks every 100 ms, so the stars may flash for a few frames before they are cleared.
That is the limit of doing it from Lua: there is no hook on the crime code to stop the rise itself.
