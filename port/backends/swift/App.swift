import AppKit
import CZpfm
import Zpfm

@main struct Application {
    @MainActor static func main() {
        // First, before anything else allocates: a std::bad_alloc that reaches
        // std::terminate from the core's C++ ends at the fatal exit, as in
        // GTK's and Qt's main (zpfm.h).
        zpfm_out_of_memory_exit_at_terminate()
        // 7zpfm reads its command line itself (NativeCommandLine): AppKit must
        // not also hand the arguments to application(_:openFiles:) as
        // documents, which would open a folder as an archive and an archive
        // twice. Launch Services' open events still arrive.
        UserDefaults.standard.register(defaults: ["NSTreatUnknownArgumentsAsOpen": "NO"])
        let app = NativeApplication.shared
        NativeLocalisation.shared.loadSavedPreference()
        // What the command line asks that is not the window ends here.
        let start = NativeCommandLine.read()
        app.setActivationPolicy(.regular)
        let delegate = AppDelegate()
        delegate.launchPath = start
        app.delegate = delegate
        withExtendedLifetime(delegate) { app.run() }
    }
}

/// The command line, read as every frontend reads it (zpfm_cli.h): one path
/// (a missing tail opens its nearest folder), "--" before a path starting
/// '-', --help, --version and --reset-settings. AppKit's own arguments (an
/// argument domain's "-Name value", an old launch's "-psn_") are passed over.
@MainActor enum NativeCommandLine {
    /// The arguments without AppKit's own: an argument domain's "-Name value"
    /// pair and an old launch's "-psn_..." (not after "--", and not "-h").
    static func withoutAppKit(_ arguments: [String]) -> [String] {
        var kept = Array(arguments.prefix(1))
        var index = 1
        while index < arguments.count {
            let argument = arguments[index]
            if argument == "--" {
                kept += arguments[index...]
                break
            }
            if argument.hasPrefix("-psn_") {
                index += 1
                continue
            }
            if argument != "-h", argument.hasPrefix("-"), argument.dropFirst().first?.isLetter == true,
                index + 1 < arguments.count
            {
                index += 2
                continue
            }
            kept.append(argument)
            index += 1
        }
        return kept
    }
    /// The path to open (nil for none); the process exits after anything else.
    static func read() -> String? {
        let arguments = withoutAppKit(CommandLine.arguments)
        var cli = ZpfCli()
        cli.struct_size = Int64(MemoryLayout<ZpfCli>.size)
        // The system's arguments hold no NUL; a copy that cannot be made is out of memory.
        let parsed = engineResult(arguments) { argv in
            let parsed = zpf_cli_parse(Int64(argv.count), argv, nil, nil, &cli)
            if parsed == ZPFM_OK && cli.error != ZPF_CLI_OK {
                say(coreText { zpf_cli_text(&cli, argv, $0, $1, $2, $3) }, alert: true)
                exit(2)
            }
            return parsed
        }
        if parsed == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
        if parsed != ZPFM_OK {
            say("7zpfm: " + resultText(parsed) + "\n", alert: true)
            exit(2)
        }
        switch cli.mode {
        case ZPF_CLI_HELP:
            FileHandle.standardOutput.write(Data(coreText { zpf_cli_usage_text($0, $1, $2, $3) }.utf8))
            exit(0)
        case ZPF_CLI_VERSION:
            exit(version())
        case ZPF_CLI_RESET:
            exit(reset(cli.reset_scope))
        default:
            return cli.start_path >= 0 ? arguments[Int(cli.start_path)] : nil
        }
    }
    /// 7zpfm's version, the engine's and its formats, as the release checks
    /// read them (the line stays English: DIVERGENCES.md).
    private static func version() -> Int32 {
        var formats: Int64 = 0
        guard let engine = try? exitingOnOutOfMemory({ try Engine() }),
            case .text(let version) = try? engine.property(ZPFM_INFO_ENGINE_VERSION),
            zpfm_format_count(&formats) == ZPFM_OK, formats > 0
        else {
            say("7zpfm: engine unavailable\n", alert: false)
            return 3
        }
        print("7zpfm \(AboutResources.productVersion): 7-Zip engine \(version), \(formats) archive formats")
        return 0
    }
    /// zpfm_settings_reset; its record line is what scripts read.
    private static func reset(_ scope: Int64) -> Int32 {
        let result = zpfm_settings_reset(scope)
        if result == ZPFM_OK {
            print("settings-reset-ok scope=\(scope)")
            return 0
        }
        let why = coreText { zpf_settings_reset_text(result, scope, $0, $1, $2, $3) }
        say(
            (why.isEmpty ? "" : "7zpfm: " + why + "\n") + "settings-reset-failed code=\(result) engine=ok\n",
            alert: false)
        return 3
    }
    /// Said on standard error; also in a box when Launch Services started the
    /// application (from the Finder or open), where nobody reads that.
    private static func say(_ text: String, alert: Bool) {
        FileHandle.standardError.write(Data(text.utf8))
        guard alert, getppid() == 1 else { return }
        let box = NSAlert()
        box.alertStyle = .critical
        box.messageText = "7zpfm"
        box.informativeText = text.trimmingCharacters(in: .whitespacesAndNewlines)
        box.addButton(withTitle: L("OK"))
        box.runModalDeclining()
    }
}
