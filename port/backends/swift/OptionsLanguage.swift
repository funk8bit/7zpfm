import AppKit
import CZpfm
import Zpfm

/// The selected shared preference takes effect only on the next process launch.
@MainActor final class OptionsLanguagePage: NSObject {
    let view = NSStackView()
    let label = NSTextField(labelWithString: L(OptionsController.languageRow.label))
    let language = NSPopUpButton(frame: .zero, pullsDown: false)
    /// The selected entry's info, as upstream's ShowLangInfo
    /// (zpf_language_list_info).
    let infoScroll = NSTextView.scrollableTextView()
    var info: NSTextView { infoScroll.documentView as! NSTextView }
    private(set) var infos = [String]()
    let note = NSTextField(
        wrappingLabelWithString:
            frontendText(ZPF_FRONTEND_TEXT_LANGUAGE_RESTART))
    private(set) var identifiers = [String]()
    var changed: ((String) -> Void)?

    override init() {
        super.init()
        view.orientation = .vertical
        view.alignment = .leading
        view.spacing = 12
        language.target = self
        language.action = #selector(selectLanguage)
        language.setAccessibilityLabel(label.stringValue)
        info.isEditable = false
        info.isSelectable = true
        info.drawsBackground = false
        infoScroll.drawsBackground = false
        infoScroll.borderType = .noBorder
        infoScroll.heightAnchor.constraint(greaterThanOrEqualToConstant: 160).isActive = true
        for child in [label, language, infoScroll, note] { view.addArrangedSubview(child) }
        for child in [language, infoScroll, note] {
            child.widthAnchor.constraint(equalTo: view.widthAnchor).isActive = true
        }
    }
    /// Upstream's "Error in Lang file" for the catalogues that did not load,
    /// or for their folder when it could not be listed, shown when the page is
    /// first shown; nil when every one loaded.
    private(set) var loadError: (title: String, text: String)?
    /// Why the list could not be made (ZPFM_OK when it was).
    private(set) var failure = ZPFM_OK
    /// The core's list, as upstream's LangPage (zpf_language_list_open): every
    /// catalogue is read, and those that do not load are named.
    func load(
        _ stored: String, directory: URL = NativeLocalisation.directory,
        systemLanguages: [String] = NativeLocalisation.systemLanguages
    ) {
        language.removeAllItems()
        identifiers = []
        infos = []
        info.string = ""
        loadError = nil
        var list: OpaquePointer?
        var listed = ZPFM_OK
        let folder = CatalogueFolder(directory)
        folder.request(setting: ZPFM_OK, stored, system: systemLanguages) { request in
            listed = zpf_language_list_open(request, &list)
        }
        loadError = folder.listError
        failure = listed
        guard listed == ZPFM_OK, let list else {
            language.isEnabled = false
            return
        }
        defer { zpf_language_list_close(list) }
        // Each entry's value, label and information, whole: out of memory (in
        // Options, outside any operation) ends 7zpfm at the fatal exit, and
        // another failure lists none, as a list that cannot be made.
        var entries: [[String]] = []
        for index in 0..<zpf_language_list_count(list) {
            let read = [
                sizedText { zpf_language_list_value(list, index, $0, $1) },
                coreTextResult { zpf_language_list_label(list, index, $0, $1, $2, $3) },
                coreTextResult { zpf_language_list_info(list, index, $0, $1, $2, $3) }
            ]
            if let failed = read.first(where: { $0.result != ZPFM_OK }) {
                if failed.result == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
                failure = failed.result
                language.isEnabled = false
                return
            }
            entries.append(read.map(\.text))
        }
        for entry in entries {
            identifiers.append(entry[0])
            language.addItem(withTitle: entry[1])
            infos.append(entry[2])
        }
        language.selectItem(at: Int(zpf_language_list_selected(list)))
        showInfo()
        let names = coreText { zpf_language_list_error_text(list, 1, $0, $1, $2, $3) }
        if !names.isEmpty {
            loadError = (coreText { zpf_language_list_error_text(list, 0, $0, $1, $2, $3) }, names)
        }
    }
    func showInfo() {
        let index = language.indexOfSelectedItem
        info.string = infos.indices.contains(index) ? infos[index] : ""
    }
    @objc func selectLanguage() {
        showInfo()
        guard language.isEnabled, identifiers.indices.contains(language.indexOfSelectedItem) else { return }
        changed?(identifiers[language.indexOfSelectedItem])
    }
}
