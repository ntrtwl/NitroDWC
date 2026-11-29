libdwcranking = library('dwcranking',
    dependencies: [nitrosdk_dep, nitrosystem_dep, nitrowifi_dep],
    include_directories: nitrodwc_includes,
    pic: false,
    sources: files(
        'src/dwc_ranksession.c'
    )
)

nitrodwc_libs += libdwcranking
