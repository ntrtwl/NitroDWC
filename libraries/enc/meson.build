libdwcenc = library('dwcenc',
    dependencies: [nitrosdk_dep, nitrosystem_dep, nitrowifi_dep],
    include_directories: nitrodwc_includes,
    c_args: enc_c_args,
    pic: false,
    sources: files(
        'src/dwc_encsession.c'
    )
)

nitrodwc_libs += libdwcenc
