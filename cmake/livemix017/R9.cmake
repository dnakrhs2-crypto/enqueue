if(TARGET LiveMixCollabProbe)
    target_sources(LiveMixCollabProbe PRIVATE "${PROJECT_SOURCE_DIR}/tools/lm_collab017/ProbeV2.cpp")
    # Observe packet keys only in the probe's transport translation unit.
    if(WIN32)
        set_property(SOURCE livemix/src/CollabTransport.cpp APPEND PROPERTY COMPILE_OPTIONS
            "$<$<STREQUAL:$<TARGET_PROPERTY:NAME>,LiveMixCollabProbe>:/FI${PROJECT_SOURCE_DIR}/tools/lm_collab017/ProbePackets.h>")
    else()
        set_property(SOURCE livemix/src/CollabTransport.cpp APPEND PROPERTY COMPILE_OPTIONS
            "$<$<STREQUAL:$<TARGET_PROPERTY:NAME>,LiveMixCollabProbe>:-include;${PROJECT_SOURCE_DIR}/tools/lm_collab017/ProbePackets.h>")
    endif()
endif()
