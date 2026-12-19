add_library(sharedDatabaseInterface_postgresql STATIC
    PostgresServer.cpp
    PostgresQuery.cpp
    PostgresStatement.cpp
    DbBindableVarray.cpp
)
target_include_directories(sharedDatabaseInterface_postgresql PRIVATE
    ${LIBPQ_INCLUDE_DIR}
    ${SWG_ENGINE_SOURCE_DIR}/shared/library/sharedDebug/include/public
    ${SWG_ENGINE_SOURCE_DIR}/shared/library/sharedFoundation/include/public
    ${SWG_ENGINE_SOURCE_DIR}/shared/library/sharedFoundationTypes/include/public
    ${SWG_ENGINE_SOURCE_DIR}/shared/library/sharedLog/include/public
    ${SWG_ENGINE_SOURCE_DIR}/shared/library/sharedSynchronization/include/public
    ${SWG_EXTERNALS_SOURCE_DIR}/ours/library/unicode/include
)
target_link_libraries(sharedDatabaseInterface_postgresql sharedDatabaseInterface ${LIBPQ_LIBRARY})
