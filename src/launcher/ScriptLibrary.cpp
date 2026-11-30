// Compiled into every script library (potato_add_game with hot reload), so the library
// exists even before the project has a script
extern "C" int potatoScriptLibraryVersion();

extern "C" int potatoScriptLibraryVersion()
{
    return 1;
}
