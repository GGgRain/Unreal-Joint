//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Commandlets/Commandlet.h"
#include "JointScriptCommandlet.generated.h"

/**
 * Runs the Joint scripting operations (UJointScriptingLibrary) without opening the editor. Same operations, same results.
 *
 * UnrealEditor-Cmd.exe <Project>.uproject -run=JointScript -op=<op> [targets] [options]
 *
 * Operations:
 *  create   : Create Joint managers and save them.                Targets: -asset=<package>[,..]
 *  compile  : Compile Joint managers and report their messages.   Targets: -asset=<package>[,..] | -linked | -all [-under=<package path>[,..]]
 *  export   : Write Joint managers to their files.                Same targets as compile. [-path=<file> for a single asset]
 *  apply    : Apply files, compile, save the Joint managers, and write the canonical documents back.
 *                                                                Targets: -path=<file or dir>[,..] | -asset=<package>[,..] | -linked | -all
 *  validate : Check and compile files against their Joint managers without changing anything (no apply, save, write or sync record).
 *             A Joint manager that doesn't exist is checked against an empty one.   Same targets as apply.
 *  status   : Compare files with their Joint managers (in sync, drift, missing file or asset, format changed). Same targets as apply.
 *  catalog  : Write joint-catalog.json and joint-text.schema.json. [-path=<dir>]
 *  link     : Link Joint managers to files and save them. A missing file is written when the format can create it.
 *                                                                Targets: -asset=<package>[,..] [-path=<file> for a single asset]
 *  unlink   : Remove the links and save the Joint managers. The files are kept.   Targets: -asset=<package>[,..]
 *
 * Options:
 *  -dryrun          apply: check, plan and compile without changing anything. export: check without writing.
 *  -create          apply: create the Joint managers that don't exist yet.
 *  -allowmismatch   apply: apply a document to a Joint manager it doesn't name (-asset).
 *  -acceptformat    apply: read a linked file whose format version changed, and record the new version.
 *  -noexport        apply: don't write the canonical documents back.
 *  -nolayout        export: don't write the node positions and sizes.
 *  -format=<class>  link, export: the format of the file (class path). Default: joint-text for .json (export), else the only format whose extensions match the file.
 *                   A linked file is always exported by the format of its link.
 *  -force           export: write over a file that has changes the Joint manager doesn't have, or that is not a document of the Joint manager.
 *  -readonly        link: never write the file from the Joint manager.
 *  -root=<dir>      Directory of the default documents instead of <Project>/JointScripts (-asset without a link, -all, catalog).
 *  -report=<file.json> Write the JSON report there.
 *
 * Relative paths are relative to the project directory. -all means every document under the root (apply, validate, status), or every Joint manager (compile, export).
 * The documents of a directory are the files whose extensions a format reads. A file that is not linked is read by the only format of its extension
 * (joint-text for .json). The report lists the dependencies each format read ("dependencies").
 * -linked means the Joint managers linked to a file (asset registry tag "JointFileLink").
 * The file of an asset is its linked file when it is linked, else <root>/<package path>.joint.json.
 *
 * Exit codes: 0 = success, 1 = invalid input, drift or format change, 2 = apply, compile or save failure, 3 = environment error (arguments, files, missing formats).
 * The engine turns 0 into 1 when anything logged an error during the run, so prefer the "exitCode" of the report.
 */
UCLASS()
class UJointScriptCommandlet : public UCommandlet
{
	GENERATED_BODY()

public:

	UJointScriptCommandlet();

	virtual int32 Main(const FString& Params) override;
};
