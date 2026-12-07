//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Commandlets/Commandlet.h"
#include "JointScriptCommandlet.generated.h"

/**
 * Works on the Joint text documents (<Project>/JointScripts) without opening the editor.
 *
 * UnrealEditor-Cmd.exe <Project>.uproject -run=JointScript -op=<op> [targets] [options]
 *
 * Operations:
 *  export   : Write Joint managers as text documents.            Targets: -asset=<package>[,..] | -linked | -all [-under=<package path>[,..]]
 *  apply    : Apply text documents, compile, and save the managers that applied without an error. Then rewrite the documents in the canonical form.
 *                                                                Targets: -path=<file or dir>[,..] | -asset=<package>[,..] | -linked | -all
 *  validate : Check text documents against the assets without changing anything. -compile also applies them in memory and compiles. Same targets as apply.
 *  status   : Report the documents whose asset differs from them (drift). Same targets as apply.
 *  catalog  : Write joint-catalog.json and joint-text.schema.json.  [-out=<dir>]
 *  link     : Link Joint managers to their documents (text first) and save them. Exports the document when it doesn't exist.
 *                                                                Targets: -asset=<package>[,..] [-path=<document> for a single asset]
 *  unlink   : Remove the links and save the managers. The documents are kept.      Targets: -asset=<package>[,..]
 *
 * Options:
 *  -dryrun        apply: plan only.
 *  -create        apply: create the managers that don't exist yet.
 *  -noexport      apply: don't rewrite the documents after saving.
 *  -readonly      link: the document is applied but never written from the asset (ex, it is generated). The document is not exported when it is missing.
 *  -nolayout      export: don't write the node positions and sizes.
 *  -out=<path>    export: .json output file (one asset only). catalog: output directory.
 *  -root=<dir>    Directory of the documents instead of <Project>/JointScripts (default document paths, -all, catalog).
 *  -report=<file.json> Write the JSON report there.
 *
 * Relative paths are relative to the project directory. -all means every document under JointScripts (apply, validate, status),
 * or every Joint manager asset (export). -linked means the managers linked to a document (asset registry tag "JointTextSource").
 * The document of an asset is its linked document when it is linked, else <root>/<package path>.joint.json.
 * Any document rewritten by apply must have a .json extension.
 *
 * Exit codes: 0 = success, 1 = validation failure or drift, 2 = apply, compile or save failure, 3 = environment error (arguments, files, assets).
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
