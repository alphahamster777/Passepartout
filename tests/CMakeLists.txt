# Desktop-only unit tests — run with `ctest --output-on-failure` from the
# build directory. They cover the logic that's pure enough to test without
# a QML engine and that has historically broken: AI response parsing, the
# content filter, persistence and .ppset import/export.
find_package(Qt6 REQUIRED COMPONENTS Test)

function(passepartout_add_test name)
    qt_add_executable(${name} ${name}.cpp)
    target_link_libraries(${name} PRIVATE Qt6::Core Qt6::Test ${ARGN})
    add_test(NAME ${name} COMMAND ${name})
endfunction()

passepartout_add_test(tst_contentfilter ContentFilter)
passepartout_add_test(tst_aisetshared AiWordSetShared AiRuleSetShared)
# QTextDocument needs a QGuiApplication (fonts), hence offscreen.
passepartout_add_test(tst_theorytextformat TheoryTextFormat)
set_tests_properties(tst_theorytextformat PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
passepartout_add_test(tst_setstorage AppController RecSetManager RecSet DictRec RuleSet)
# Builds malicious .ppset fixtures with the same QZipWriter the app uses.
if(Qt6_VERSION VERSION_GREATER_EQUAL "6.10.0")
    target_link_libraries(tst_setstorage PRIVATE Qt6::CorePrivate)
else()
    target_include_directories(tst_setstorage PRIVATE ${Qt6Core_PRIVATE_INCLUDE_DIRS})
endif()

passepartout_add_test(tst_backupindex BackupIndex)

# functions/main.py re-implements the prompts, schemas, limits and content
# filter normalization in Python. backend_parity_dump prints the C++ side of
# each; test_backend_parity.py imports main.py (with the Firebase SDKs
# stubbed out) and fails on any difference.
qt_add_executable(backend_parity_dump backend_parity_dump.cpp)
target_link_libraries(backend_parity_dump PRIVATE Qt6::Core ContentFilter AiWordSetShared AiRuleSetShared)

find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    add_test(NAME backend_parity
             COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/test_backend_parity.py
                     $<TARGET_FILE:backend_parity_dump>)
    # functions/backup.py's sync/restore protocol and 100 MB quota, against
    # in-memory Firestore/Storage fakes.
    add_test(NAME backup_function
             COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/test_backup.py)
endif()

# Needs a real window and Qt Quick Controls, so it runs on the offscreen
# platform plugin.
find_package(Qt6 REQUIRED COMPONENTS Qml Quick)
passepartout_add_test(tst_popupback PopupBackHandler Qt6::Qml Qt6::Quick)
set_tests_properties(tst_popupback PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
