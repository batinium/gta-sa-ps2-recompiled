// [sa] Commands of CLEO+ and of other CLEO plug-ins that this build runs itself (src/game/sa_cleo_plus.cpp). Same format as
// sa_cleo_opcodes.inc (read by sa_cleo.cpp and by tools/cleo_opcodes.py, which parses the CLEO_OP lines).
// Names and operand lists follow the public command lists (Sanny Builder Library, CLEO+ readme): see docs/CLEO.md "CLEO+".
// A command that calls PC code is NOT here: it stays unknown and stops the script.
//   operands: i int  f float  n int or float  s text  l jump label  c ped  v vehicle  j object   (outputs) I F N S

// ---- switch tables (the game's own: 0871 / 0872) ----
CLEO_OP(0x0871, "SWITCH_START", "iiilnlnlnlnlnlnlnl", Host)    // value, case count, has default, default label, 7 x (case, label)
CLEO_OP(0x0872, "SWITCH_CONTINUED", "nlnlnlnlnlnlnlnlnl", Host) // 9 more (case, label) pairs

// ---- ini files inside the mod folder ----
CLEO_OP(0x0AF0, "READ_INT_FROM_INI_FILE", "sssI", Host)
CLEO_OP(0x0AF1, "WRITE_INT_TO_INI_FILE", "isss", Host)
CLEO_OP(0x0AF2, "READ_FLOAT_FROM_INI_FILE", "sssF", Host)
CLEO_OP(0x0AF3, "WRITE_FLOAT_TO_INI_FILE", "fsss", Host)
CLEO_OP(0x0AF4, "READ_STRING_FROM_INI_FILE", "sssS", Host)
CLEO_OP(0x0AF5, "WRITE_STRING_TO_INI_FILE", "ssss", Host)

// ---- folders and copies inside the mod folder (CLEO 4's file commands; conditions: true when it worked) ----
CLEO_OP(0x0AE4, "DOES_DIRECTORY_EXIST", "s", Host)
CLEO_OP(0x0AE5, "CREATE_DIRECTORY", "s", Host)               // with its parents; writes stay in the script's own mod
CLEO_OP(0x0B00, "DELETE_FILE", "s", Host)
CLEO_OP(0x0B01, "DELETE_DIRECTORY", "si", Host)              // folder, with what is in it (1) or only when empty (0); never the mod folder itself
CLEO_OP(0x0B04, "COPY_FILE", "ss", Host)                     // from, to (an existing file is replaced); 16 MB at most
CLEO_OP(0x0B02, "MOVE_FILE", "ss", Host)                     // from, to: never over a file that is there
CLEO_OP(0x0B03, "MOVE_DIRECTORY", "ss", Host)                // from, to: never the mod folder, never into itself, never over a folder that is there
CLEO_OP(0x0B05, "COPY_DIRECTORY", "ss", Host)                // from, to (files there are replaced); 64 MB at most, never into itself

// ---- the PC game's input and state tests ----
CLEO_OP(0x0A4A, "GET_PC_MOUSE_MOVEMENT", "FF", Host)          // no mouse look here: 0, 0
CLEO_OP(0x0A4B, "IS_PC_USING_JOYPAD", "", Host)               // the gamepad or the touch pad was used last, not the keyboard / mouse
CLEO_OP(0x0E25, "IS_ON_CUTSCENE", "", Host)                   // false: the cutscene state is not read in this version
CLEO_OP(0x0EB7, "IS_ON_SCRIPTED_CUTSCENE", "", Host)          // false, same reason
CLEO_OP(0x0E1D, "IS_ON_MISSION", "", Host)                    // the main script's ONMISSION variable
CLEO_OP(0x0E40, "GET_CURRENT_HOUR", "I", Host)                // CClock::ms_nGameClockHours
CLEO_OP(0x0E4D, "RANDOM_PERCENT", "i", Host)
CLEO_OP(0x0EBC, "GENERATE_RANDOM_INT_IN_RANGE_WITH_SEED", "iiiI", Host)
CLEO_OP(0x0E3D, "IS_KEY_JUST_PRESSED", "i", Host)             // Windows virtual-key code, same mapping as 0AB0

CLEO_OP(0x0EFE, "GET_LOADED_LIBRARY", "sI", Host)              // 0 and false, but for the plug-ins this build has a stand-in for

// ---- distance tests (sphere of the radius, positions of the entities) ----
CLEO_OP(0x0EBE, "LOCATE_CAMERA_DISTANCE_TO_COORDINATES", "ffff", Host)
CLEO_OP(0x0EEA, "LOCATE_CHAR_DISTANCE_TO_COORDINATES", "cffff", Host)
CLEO_OP(0x0EEB, "LOCATE_CAR_DISTANCE_TO_COORDINATES", "vffff", Host)
CLEO_OP(0x0EE4, "LOCATE_CHAR_DISTANCE_TO_CHAR", "ccf", Host)
CLEO_OP(0x0EE5, "LOCATE_CHAR_DISTANCE_TO_CAR", "cvf", Host)
CLEO_OP(0x0EE6, "LOCATE_CHAR_DISTANCE_TO_OBJECT", "cjf", Host)
CLEO_OP(0x0EE7, "LOCATE_CAR_DISTANCE_TO_OBJECT", "vjf", Host)
CLEO_OP(0x0EE8, "LOCATE_CAR_DISTANCE_TO_CAR", "vvf", Host)
CLEO_OP(0x0EE9, "LOCATE_OBJECT_DISTANCE_TO_OBJECT", "jjf", Host)

// ---- lists (a handle works in every script) ----
CLEO_OP(0x0E72, "CREATE_LIST", "iI", Host)
CLEO_OP(0x0E73, "DELETE_LIST", "i", Host)
CLEO_OP(0x0E74, "LIST_ADD", "in", Host)
CLEO_OP(0x0E75, "LIST_REMOVE_VALUE", "in", Host)
CLEO_OP(0x0E76, "LIST_REMOVE_INDEX", "ii", Host)
CLEO_OP(0x0E77, "GET_LIST_SIZE", "iI", Host)
CLEO_OP(0x0E78, "GET_LIST_VALUE_BY_INDEX", "iiN", Host)
CLEO_OP(0x0E79, "RESET_LIST", "i", Host)
CLEO_OP(0x0E7A, "GET_LIST_STRING_VALUE_BY_INDEX", "iiS", Host)
CLEO_OP(0x0E7B, "LIST_ADD_STRING", "is", Host)
CLEO_OP(0x0E7C, "LIST_REMOVE_STRING_VALUE", "is", Host)
CLEO_OP(0x0E7D, "LIST_REMOVE_INDEX_RANGE", "iii", Host)

// ---- the script's own memory, labels, variables; fields of people and cars through the table of sa_cleo_memshim.cpp ----
CLEO_OP(0x0D2E, "SET_SCRIPT_VAR", "iin", Host)
CLEO_OP(0x0D2F, "GET_SCRIPT_VAR", "iiN", Host)
CLEO_OP(0x0D37, "WRITE_STRUCT_PARAM", "iin", Host)             // address + index * 4
CLEO_OP(0x0D38, "READ_STRUCT_PARAM", "iiN", Host)
CLEO_OP(0x0D4E, "READ_STRUCT_OFFSET", "iiiN", Host)            // address, offset, size
CLEO_OP(0x0E28, "WRITE_STRUCT_OFFSET", "iiin", Host)
CLEO_OP(0x0EE2, "READ_STRUCT_OFFSET_MULTI", "iiii*", Host)     // address, offset, count, size, variables
CLEO_OP(0x0EE3, "WRITE_STRUCT_OFFSET_MULTI", "iiii*", Host)

// ---- people, cars, objects ----
CLEO_OP(0x0E33, "GET_PICKUP_THIS_COORD", "fffiI", Host)          // [sa] the pickup within 1 m of the point (sa_cleo_ext.cpp); condition: found
CLEO_OP(0x0ABE, "IS_CAR_ENGINE_ON", "v", Host)
CLEO_OP(0x0ABD, "IS_CAR_SIREN_ON", "v", Host)                 // the car's siren / alarm flag (the game's own, +0x435 bit 7)
CLEO_OP(0x0ABF, "CLEO_SET_CAR_ENGINE_ON", "vn", Host)         // the game's SET_CAR_ENGINE_ON (0918)
CLEO_OP(0x0D39, "GET_CHAR_MAX_HEALTH", "cF", Host)
CLEO_OP(0x0D3A, "GET_COLLISION_BETWEEN_POINTS", "ffffffiiiiiiiiiiFFFI", Host) // the game's CWorld::ProcessLineOfSight: the point, the entity and the hit (into the colPoint memory); SA_CLEO_LINE=0: hit or not, the point is the end of the line
CLEO_OP(0x0E01, "CREATE_OBJECT_NO_SAVE", "mfffiiJ", Host)      // the game's CREATE_OBJECT; a mission's cleanup leaves the object
CLEO_OP(0x0E08, "IS_CAR_SCRIPT_CONTROLLED", "v", Host)
CLEO_OP(0x0E09, "MARK_CAR_AS_NEEDED", "v", Host)
CLEO_OP(0x0E0A, "IS_CHAR_SCRIPT_CONTROLLED", "c", Host)
CLEO_OP(0x0E0B, "MARK_CHAR_AS_NEEDED", "c", Host)
CLEO_OP(0x0E12, "GET_VEHICLE_SUBCLASS", "vI", Host)            // from the model number (the game's own 212 models)
CLEO_OP(0x0E13, "GET_ENTITY_TYPE", "iI", Host)
CLEO_OP(0x0E14, "INIT_EXTENDED_CHAR_VARS", "csi", Host)
CLEO_OP(0x0E15, "SET_EXTENDED_CHAR_VAR", "csin", Host)
CLEO_OP(0x0E16, "GET_EXTENDED_CHAR_VAR", "csiN", Host)
CLEO_OP(0x0E17, "INIT_EXTENDED_CAR_VARS", "vsi", Host)
CLEO_OP(0x0E18, "SET_EXTENDED_CAR_VAR", "vsin", Host)
CLEO_OP(0x0E19, "GET_EXTENDED_CAR_VAR", "vsiN", Host)
CLEO_OP(0x0E24, "FIX_CHAR_GROUND_BRIGHTNESS_AND_FADE_IN", "ciii", Host) // left out: the person is there at once
CLEO_OP(0x0E32, "SET_CHAR_COORDINATES_SIMPLE", "cfff", Host)
CLEO_OP(0x0E42, "IS_CHAR_DOING_TASK_ID", "ci", Host)
CLEO_OP(0x0E43, "GET_CHAR_TASK_POINTER_BY_ID", "ciI", Host)
CLEO_OP(0x0E44, "GET_CHAR_KILL_TARGET_CHAR", "cI", Host)       // always nobody
CLEO_OP(0x0E46, "IS_CHAR_USING_GUN", "c", Host)
CLEO_OP(0x0E47, "IS_CHAR_FIGHTING", "c", Host)
CLEO_OP(0x0E49, "IS_CHAR_ENTERING_ANY_CAR", "c", Host)
CLEO_OP(0x0E4B, "IS_CHAR_PLAYING_ANY_SCRIPT_ANIMATION", "ci", Host)
CLEO_OP(0x0E4C, "IS_CHAR_DOING_ANY_IMPORTANT_TASK", "ci", Host)
CLEO_OP(0x0E93, "IS_CAR_REALLY_IN_AIR", "v", Host)             // always false
CLEO_OP(0x0E97, "CLEAR_CHAR_SECONDARY_TASKS", "c", Host)       // left out
CLEO_OP(0x0EA4, "IS_CHAR_ON_FIRE", "c", Host)
CLEO_OP(0x0EA7, "GET_ANY_CHAR_NO_SAVE_RECURSIVE", "iII", Host)
CLEO_OP(0x0EA8, "GET_ANY_CAR_NO_SAVE_RECURSIVE", "iII", Host)
CLEO_OP(0x0EA9, "GET_ANY_OBJECT_NO_SAVE_RECURSIVE", "iII", Host)
CLEO_OP(0x0EAB, "GET_CHAR_PEDSTATE", "cI", Host)
CLEO_OP(0x0EAC, "GET_CHAR_PROOFS", "cIIIII", Host)             // always none
CLEO_OP(0x0EB1, "GET_CHAR_STAT_ID", "cI", Host)
CLEO_OP(0x0EB4, "SET_CAR_COORDINATES_SIMPLE", "vfff", Host)
CLEO_OP(0x0EB5, "GET_CHAR_DAMAGE_LAST_FRAME", "cIIIF", Host)   // who and with what; the part of the body 3 and the strength 1
CLEO_OP(0x0EBA, "GET_MODEL_PED_TYPE_AND_STAT", "iII", Host)
CLEO_OP(0x0EC8, "GET_CHAR_RANDOM_SEED", "cI", Host)
CLEO_OP(0x0EC9, "GET_CAR_RANDOM_SEED", "vI", Host)
CLEO_OP(0x0ECB, "GET_CHAR_MOVE_STATE", "cI", Host)
CLEO_OP(0x0EEC, "LOCATE_OBJECT_DISTANCE_TO_COORDINATES", "jffff", Host)
CLEO_OP(0x0EFC, "GET_CAR_VALUE", "vI", Host)                 // 20000 for every car
CLEO_OP(0x0EFA, "GET_CHAR_FEAR", "cI", Host)

// ---- models, weapons ----
CLEO_OP(0x0E5B, "GET_CAR_DUMMY_COORD", "viiiFFF", Host)           // car, which dummy (0 light front ... 7 engine, 8 gas cap), in the world (1) or on the car, mirrored (1) or not
CLEO_OP(0x0EF8, "GET_MODEL_INFO", "iI", Host)                    // the game's record of a model: its colours (PC offsets 688-720) can be read from it, nothing else
CLEO_OP(0x0EF9, "GET_CAR_ANIMGROUP", "vI", Host)                 // the handling's number for the person's animations in the car (0 a car, 28 a tractor)
CLEO_OP(0x0E26, "IS_WEAPON_FIRE_TYPE", "ii", Host)
CLEO_OP(0x0E9C, "GET_MODEL_BY_NAME", "sI", Host)
CLEO_OP(0x0E7F, "GET_MODEL_TYPE", "iI", Host)                    // the game's own kind of model (1 object, 3 timed, 4 weapon, 5 clump, 6 vehicle, 7 person, 8 LOD); 0 none
CLEO_OP(0x0E84, "GET_WEAPONINFO", "iiI", Host)                   // the game's record of a weapon at a skill (CWeaponInfo::GetWeaponInfo)
CLEO_OP(0x0E88, "GET_WEAPONINFO_TOTAL_CLIP", "iI", Host)         // the clip size of such a record
CLEO_OP(0x0E9E, "GET_MODEL_DOESNT_EXIST_IN_RANGE", "iiI", Host)  // a free special character slot (models 290-299), whatever the range: the console game has no room for new person models
CLEO_OP(0x0E9A, "LOAD_SPECIAL_CHARACTER_FOR_ID", "is", Host)     // that slot gets the disc's person of the name (as 023C)
CLEO_OP(0x0E9B, "UNLOAD_SPECIAL_CHARACTER_FROM_ID", "i", Host)   // the slot is given back (as 0296)
CLEO_OP(0x0F17, "GET_MODEL_NAME_POINTER", "iI", Host)

// ---- things the PC plug-in draws itself (a phone in a hand, an umbrella): a number comes back, nothing is drawn ----
CLEO_OP(0x0E2E, "CREATE_RENDER_OBJECT_TO_CHAR_BONE", "ciiffffffI", Host)
CLEO_OP(0x0E2F, "DELETE_RENDER_OBJECT", "i", Host)
CLEO_OP(0x0E30, "SET_RENDER_OBJECT_AUTO_HIDE", "iiii", Host)
CLEO_OP(0x0E31, "SET_RENDER_OBJECT_VISIBLE", "ii", Host)
CLEO_OP(0x0E37, "SET_RENDER_OBJECT_SCALE", "ifff", Host)
CLEO_OP(0x0F00, "LOAD_SPECIAL_MODEL", "ssI", Host)
CLEO_OP(0x0F01, "REMOVE_SPECIAL_MODEL", "i", Host)
CLEO_OP(0x0F02, "CREATE_RENDER_OBJECT_TO_CHAR_BONE_FROM_SPECIAL", "ciiffffffI", Host)
CLEO_OP(0x0F04, "CREATE_RENDER_OBJECT_TO_OBJECT_FROM_SPECIAL", "jiffffffI", Host)

// ---- lines through the world, matrices (Urbanize's people who lean on a wall) ----
CLEO_OP(0x0D3B, "GET_COLPOINT_NORMAL_VECTOR", "iFFF", Host)      // of a hit 0D3A wrote into the script's own memory
CLEO_OP(0x0D3C, "GET_COLPOINT_SURFACE", "iI", Host)              // the surface number (the same list on both games)
CLEO_OP(0x0EB3, "CONVERT_DIRECTION_TO_QUAT", "ifff", Host)       // a turn that takes the forward axis to the direction, written as x y z w
CLEO_OP(0x0D16, "SET_MATRIX_ROTATION_FROM_QUAT", "ii", Host)     // only the matrix of a live object, or the script's own memory
CLEO_OP(0x0D04, "GET_MATRIX_Z_ANGLE", "iF", Host)                // the heading of the matrix's forward axis, degrees

// ---- missions ----
CLEO_OP(0x0EC7, "GET_FADE_ALPHA", "F", Host)                     // the screen fade, 0 (none) to 255
CLEO_OP(0x0F16, "SET_ON_MISSION", "i", Host)                     // the main script's ONMISSION variable (a write of a game variable: script access)
CLEO_OP(0x0F0A, "RETURN_TIMES", "i", Host)                       // drops that many GOSUB levels but the outermost, so that the RETURN after it goes back to the first GOSUB
CLEO_OP(0x0E6F, "STREAM_CUSTOM_SCRIPT_FROM_LABEL", "l*", Host)   // [sa] a new script of the same file that starts at the label, the values in its first variables (sa_cleo.cpp)

// ---- the world, numbers ----
CLEO_OP(0x0D59, "GET_CURRENT_WEATHER", "I", Host)
CLEO_OP(0x0E04, "GET_NEXT_WEATHER", "I", Host)
CLEO_OP(0x0E06, "GET_RAIN_INTENSITY", "F", Host)
CLEO_OP(0x0E1F, "EASE", "fiiF", Host)
CLEO_OP(0x0E21, "GET_AUDIO_SFX_VOLUME", "F", Host)             // 1: the player's own volume is applied to the sound anyway
CLEO_OP(0x0E27, "GET_ANGLE_FROM_TWO_COORDS", "ffffF", Host)
CLEO_OP(0x0E2C, "GET_CURRENT_SAVE_SLOT", "I", Host)            // always 1
CLEO_OP(0x0E41, "GET_CURRENT_MINUTE", "I", Host)
CLEO_OP(0x0E45, "FRAME_MOD", "i", Host)
CLEO_OP(0x0E6C, "GET_DAY_NIGHT_BALANCE", "F", Host)
CLEO_OP(0x0EF3, "LERP", "fffF", Host)
CLEO_OP(0x0EF7, "CLAMP_INT", "iiiI", Host)
CLEO_OP(0x0F0F, "GET_DISTANCE_MULTIPLIER", "FF", Host)         // 1 and 1

// ---- script events: the script may ask for one, none is sent ----
CLEO_OP(0x0ED0, "RETURN_SCRIPT_EVENT", "", Host)
CLEO_OP(0x0ED5, "SET_SCRIPT_EVENT_CAR_CREATE", "ilV", Host)
