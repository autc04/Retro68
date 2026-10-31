#   Copyright 2012 Wolfgang Thaller.
#
#   This file is part of Retro68.
#
#   Retro68 is free software: you can redistribute it and/or modify
#   it under the terms of the GNU General Public License as published by
#   the Free Software Foundation, either version 3 of the License, or
#   (at your option) any later version.
#
#   Retro68 is distributed in the hope that it will be useful,
#   but WITHOUT ANY WARRANTY; without even the implied warranty of
#   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
#   GNU General Public License for more details.
#
#   You should have received a copy of the GNU General Public License
#   along with Retro68.  If not, see <http://www.gnu.org/licenses/>.

find_package(Boost CONFIG COMPONENTS wave filesystem thread regex program_options REQUIRED)

# Look for bison.
    # We need Version 3, and Mac OS X still comes with an outdated version (2.3).
    # So we just add the path where the homebrew package manager installs its
    # "keg-only" version. Shouldn't hurt on Linux.
set(CMAKE_PROGRAM_PATH ${CMAKE_PROGRAM_PATH} "/opt/homebrew/opt/bison/bin" "/usr/local/opt/bison/bin")
find_package(BISON 3.0.2)

if(NOT Boost_FOUND)
    message(FATAL_ERROR "The boost libraries have not been found.")
endif()

if(NOT BISON_FOUND)
    message(FATAL_ERROR "GNU Bison version 3.0.2 or later is required.")
endif()

include_directories(. ${CMAKE_CURRENT_BINARY_DIR})

set(BISON_OUTPUTS ${CMAKE_CURRENT_BINARY_DIR}/RezParser.generated.cc ${CMAKE_CURRENT_BINARY_DIR}/RezParser.generated.hh
    ${CMAKE_CURRENT_BINARY_DIR}/location.hh ${CMAKE_CURRENT_BINARY_DIR}/position.hh
    ${CMAKE_CURRENT_BINARY_DIR}/stack.hh)

add_custom_command(OUTPUT ${BISON_OUTPUTS}
        COMMAND ${BISON_EXECUTABLE}
        ARGS -o ${CMAKE_CURRENT_BINARY_DIR}/RezParser.generated.cc RezParser.yy
        DEPENDS RezParser.yy
        COMMENT "[BISON][RezParser] Building parser with bison ${BISON_VERSION}"
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})


add_library(RezLib
        RezParser.yy
        ${BISON_OUTPUTS}

        RezLexer.h
        RezLexer.cc
        RezLexerWaveToken.h
        RezLexerNextToken.cc

        RezWorld.cc
        RezWorld.h

        TypeSpec.h

        Format.h Format.cc

        ResSpec.h

        Core/Id.h
        Core/Name.h
        Core/Overloads.h
        Core/Value.h
        Core/Model.h
        Core/Bits.h Core/Bits.cc
        Core/Expr.h Core/Expr.cc
        Core/GraphBuild.h Core/GraphBuild.cc
        Core/GraphEval.h Core/GraphEval.cc
        Core/LayoutBuilder.h Core/LayoutBuilder.cc
        Core/DataCompoundLayoutBuilder.h Core/DataCompoundLayoutBuilder.cc
        Core/Compile.h Core/Compile.cc
        Core/Journal.h Core/Journal.cc
        Core/Decompile.h Core/Decompile.cc

        Diagnostic.h Diagnostic.cc
    )
target_link_libraries(RezLib ResourceFiles Boost::wave Boost::filesystem Boost::thread Boost::regex Boost::program_options)

add_executable(Rez
        Rez.cc
    )
target_link_libraries(Rez RezLib ResourceFiles Boost::wave Boost::filesystem Boost::thread Boost::regex Boost::program_options)

add_executable(DeRez
        DeRez.cc
    )
target_link_libraries(DeRez RezLib ResourceFiles Boost::program_options)

install(TARGETS Rez RUNTIME DESTINATION bin)
install(TARGETS DeRez RUNTIME DESTINATION bin)

add_subdirectory(Test)
