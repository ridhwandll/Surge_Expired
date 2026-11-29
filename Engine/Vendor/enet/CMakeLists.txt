add_library(enet STATIC
    callbacks.c
    compress.c
    host.c
    list.c
    packet.c
    peer.c
    protocol.c
    win32.c
)
target_include_directories(enet PUBLIC include)
target_link_libraries(enet PUBLIC ws2_32 winmm)
set_target_properties(enet PROPERTIES FOLDER Dependencies)
