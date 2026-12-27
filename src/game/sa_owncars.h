// [sa] What an added vehicle has of its own beyond its model id (docs/MODS_IDS.md "New vehicles"): a row of the handling table, a row of the
// vehicle sound table; and the guard for saves that name a vehicle the game no longer has (the mod was taken out).
//
// Handling: the game's table has 210 names and is followed directly by the tables of the motorbikes, aircraft and boats. A new name gets a
// row in a block of the game's heap whose distance from the table is a whole number of rows, so the game's own loader fills it with its
// own index arithmetic. A vehicle's row pointer is set when it is made: the constructors run with the row of the car it stands in for
// holding the new car's values, afterwards that row is put back and the vehicle points at its own. SA_NEWIDS_HANDLING=0: as before
// (the values of the car it stands in for).
// Sound: lines of a mod's gtasa_vehicleAudioSettings.cfg (the file the PC's limit adjuster reads). SA_NEWIDS_AUDIO=0: as before.
// Saves: SA_SAVE_CARGUARD=0: as before (the game asks for a model that is not there and stops).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

class PS2Runtime;
struct R5900Context;

namespace gtasa::owncars
{
    bool handlingOn();
    bool audioOn();

    struct Handling
    {
        int id = -1;            // the vehicle's model id
        std::string name;       // its name in handling.cfg, upper case, which the disc does not have
        std::string donorName;  // the disc's name whose row the vehicle's model info has
    };
    void setHandling(std::vector<Handling> cars); // any thread

    struct AudioRow // the PC file's columns, without the one the PS2's table does not have (the bass factor, column F)
    {
        std::string model; // lower case
        int id = -1;
        int type = 0, engineOn = -1, engineOff = -1, bass = 0;
        float pitch = 1.0f;
        int horn = -1;
        float hornPitch = 1.0f;
        int door = -1, upgrade = 0, station = 0, radio = 0, nameType = 0;
        float volume = 0.0f;
    };
    // The lines of such a file. A line that does not fit is left out with a note.
    std::vector<AudioRow> parseAudio(const std::vector<uint8_t> &file, std::vector<std::string> &notes);
    void setAudio(std::vector<AudioRow> rows); // rows with an id; any thread

    // One line for `newids cars`: "handling own (NAME)" / "handling donor", "sound own" / "sound donor".
    std::string ownRowsText(int id);

    void install(PS2Runtime &runtime, bool newCars);
}
