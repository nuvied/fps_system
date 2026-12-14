#include "EditorApp.h"

#include <SDL3/SDL_main.h>

int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;
    fps::editor::EditorApp editor;
    return editor.Run();
}
