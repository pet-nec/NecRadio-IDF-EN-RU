idf_component_register(
    SRCS "ui.c"
    INCLUDE_DIRS "include" "../app/include"
    REQUIRES board display player stations storage settings radiobrowser logo clock weather btlink fm dlna yamusic audius jamendo
)
