import SwiftUI
import IDeviceSwift
import NimbleViews
import NimbleExtensions

struct InstalledAppsView: View {
    @ObservedObject var model: InstalledAppsModel
    @ObservedObject private var blacklist = UninstallBlacklist.shared
    @State private var searchText = ""
    @State private var showsOtherApps = false
    @State private var isEditing = false
    @State private var selectedIDs: Set<String> = []
    @State private var removal: DeviceUninstallSelection?
    @State private var confirmsRemoval = false
    @State private var otherRemoval: DeviceUninstallSelection?

    private var listedApps: [IDeviceInstalledApp] {
        showsOtherApps ? model.otherApps : model.apps
    }

    private var unprotectedApps: [IDeviceInstalledApp] {
        listedApps.filter { !blacklist.contains($0.id) }
    }

    private var visibleApps: [IDeviceInstalledApp] {
        unprotectedApps.filter {
            searchText.isEmpty || $0.name.localizedCaseInsensitiveContains(searchText) ||
                $0.id.localizedCaseInsensitiveContains(searchText)
        }
    }

    private var selectableVisibleIDs: Set<String> {
        Set(visibleApps.filter { restriction($0) == nil }.map(\.id))
    }

    private var selectedApps: [IDeviceInstalledApp] {
        unprotectedApps.filter { selectedIDs.contains($0.id) && restriction($0) == nil }
    }

    var body: some View {
        NBListAdaptable(rendersAurora: false, adaptsContainerText: false) {
            NBSection("On This Device") {
                Button {
                    if model.isLoading {
                        model.cancelLoading()
                    } else {
                        selectedIDs.removeAll()
                        model.load()
                    }
                } label: {
                    HStack(spacing: 12) {
                        if model.isLoading {
                            ProgressView().nbThemeTint(.accent)
                            Text("Cancel Loading")
                        } else {
                            Label("Load Apps", systemImage: "arrow.down.app")
                        }
                    }
                    .frame(maxWidth: .infinity, minHeight: 32, alignment: .leading)
                    .nbThemeForeground(.accent)
                }
                .disabled(model.isUninstalling)
                if model.hasLoaded {
                    Toggle("Show Other Installed Apps", isOn: $showsOtherApps)
                        .disabled(model.isLoading || model.isUninstalling)
                }
                if let error = model.error {
                    Text(error).font(.callout).nbThemeForeground(.danger)
                }
            }
            if model.isUninstalling {
                NBSection("Uninstalling", secondary: "\(model.uninstallCompleted)/\(model.uninstallTotal)") {
                    VStack(alignment: .leading, spacing: 8) {
                        Text(model.uninstallStopRequested ? "Finishing active removals…" : uninstallActivity)
                            .font(.callout).nbThemeForeground(.text)
                        ProgressView(value: Double(model.uninstallCompleted), total: Double(model.uninstallTotal))
                            .nbThemeTint(.accent)
                    }
                    Button("Stop After Active Removals") { model.stopUninstalling() }
                        .disabled(model.uninstallStopRequested)
                }
            } else if let summary = model.uninstallSummary {
                NBSection("Uninstall Results") {
                    Text(summary).font(.callout).nbThemeForeground(.textSecondary)
                }
            }
            if !visibleApps.isEmpty {
                NBSection(showsOtherApps ? "Other Installed Apps" : "Installed Apps", secondary: visibleApps.count.description) {
                    if showsOtherApps {
                        Text("This list can include App Store apps. Choose the apps you want to remove.")
                            .font(.callout).nbThemeForeground(.textSecondary)
                    }
                    ForEach(visibleApps) { app in
                        InstalledAppRow(app: app, restriction: restriction(app), status: model.uninstallStatuses[app.id], isEditing: isEditing,
                            isSelected: selectedIDs.contains(app.id),
                            onToggle: { toggle(app) },
                            onUninstall: { presentRemoval([app]) },
                            onBlacklist: { blacklist.add(app) })
                            .allowsHitTesting(!model.isLoading && !model.isUninstalling)
                    }
                }
            } else if model.hasLoaded, !model.isLoading, !model.isUninstalling {
                NBSection(showsOtherApps ? "Other Installed Apps" : "Installed Apps") {
                    Text(searchText.isEmpty
                         ? emptyListMessage
                         : "No apps match your search.")
                        .nbThemeForeground(.textSecondary)
                }
            }
            DeviceConnectionSetupView(failureInstructions: "Once connected, retry unfinished apps here or tap Load Apps to refresh.")
        }
        .searchable(text: $searchText, placement: .navigationBarDrawer(displayMode: .always))
        .refreshable { await refresh() }
        .toolbar {
            ToolbarItemGroup(placement: .topBarLeading) {
                Button(isEditing ? "Done" : "Edit") {
                    isEditing.toggle()
                    if !isEditing { selectedIDs.removeAll() }
                }
                .disabled(!model.hasLoaded || model.isLoading || model.isUninstalling)
                if isEditing, !showsOtherApps {
                    Button {
                        let visible = selectableVisibleIDs
                        if visible.isSubset(of: selectedIDs) { selectedIDs.subtract(visible) }
                        else { selectedIDs.formUnion(visible) }
                    } label: {
                        SelectionCheckIcon(isSelected: !selectableVisibleIDs.isEmpty && selectableVisibleIDs.isSubset(of: selectedIDs))
                    }
                    .accessibilityLabel("Select or deselect all visible apps")
                    .disabled(selectableVisibleIDs.isEmpty || model.isLoading || model.isUninstalling)
                }
            }
            ToolbarItemGroup(placement: .topBarTrailing) {
                if isEditing {
                    Button(role: .destructive) {
                        presentRemoval(selectedApps)
                    } label: {
                        Label("Uninstall \(selectedApps.count)", systemImage: "minus.circle")
                    }
                    .disabled(selectedApps.isEmpty || model.isLoading || model.isUninstalling)
                }
            }
        }
        .alert("Uninstall selected apps?", isPresented: $confirmsRemoval, presenting: removal) { selection in
            Button(selection.apps.count == 1 ? "Uninstall App" : "Uninstall \(selection.apps.count) Apps", role: .destructive) {
                if model.uninstall(selection.apps) {
                    isEditing = false
                    selectedIDs.removeAll()
                }
            }
            Button("Cancel", role: .cancel) {}
        } message: { selection in
            Text("This permanently deletes \(selection.apps.count == 1 ? selection.apps[0].name : "the \(selection.apps.count) selected apps") and their data from this device. Files saved in Asign's library are kept.")
        }
        .sheet(item: $otherRemoval) { selection in
            NavigationStack {
                List {
                    Section {
                        ForEach(selection.apps) { app in
                            VStack(alignment: .leading) {
                                Text(app.name)
                                Text(app.id).font(.caption).foregroundStyle(.secondary)
                            }
                        }
                    } footer: {
                        Text("Uninstalling permanently deletes these apps and their data from this device.")
                    }
                }
                .navigationTitle("Review Removal")
                .navigationBarTitleDisplayMode(.inline)
                .toolbar {
                    ToolbarItem(placement: .cancellationAction) {
                        Button("Cancel") { otherRemoval = nil }
                    }
                    ToolbarItem(placement: .confirmationAction) {
                        Button("Uninstall \(selection.apps.count)", role: .destructive) {
                            if model.uninstall(selection.apps, fromOtherApps: true) {
                                isEditing = false
                                selectedIDs.removeAll()
                            }
                            otherRemoval = nil
                        }
                    }
                }
            }
        }
        .onAppear {
            blacklist.reload()
            selectedIDs.subtract(blacklist.entries.keys)
        }
        .task { await model.restoreSavedApps() }
        .onChange(of: blacklist.entries) { entries in
            selectedIDs.subtract(entries.keys)
        }
        .onChange(of: showsOtherApps) { _ in
            selectedIDs.removeAll()
        }
        .onChange(of: listedApps.map(\.id)) { ids in
            selectedIDs.formIntersection(ids)
        }
    }

    private var emptyListMessage: String {
        if !listedApps.isEmpty { return "All loaded apps are blacklisted. Manage them in Settings → Blacklisted Apps." }
        return showsOtherApps ? "No other removable apps are on this device." : "No verified Asign-installed apps are on this device."
    }

    private var uninstallActivity: String {
        if let name = model.uninstallCurrentAppName { return "Uninstalling \(name)…" }
        if model.uninstallActiveCount > 0 { return "Uninstalling \(model.uninstallActiveCount) apps…" }
        return "Preparing removals…"
    }

    private func presentRemoval(_ apps: [IDeviceInstalledApp]) {
        guard !model.isLoading, !model.isUninstalling else { return }
        let eligible = apps.filter { !blacklist.contains($0.id) && restriction($0) == nil }
        guard !eligible.isEmpty else { return }
        let selection = DeviceUninstallSelection(apps: eligible)
        if showsOtherApps {
            otherRemoval = selection
        } else {
            removal = selection
            confirmsRemoval = true
        }
    }

    private func refresh() async {
        guard !model.isUninstalling else { return }
        selectedIDs.removeAll()
        model.load()
        // Let the model own the task across tab changes; keep pull-to-refresh
        // active until the native clients and connection preparation finish.
        while model.isLoading {
            do { try await Task.sleep(nanoseconds: 100_000_000) }
            catch { return }
        }
    }

    private func restriction(_ app: IDeviceInstalledApp) -> String? {
        app.removalRestriction(hostBundleIdentifier: Bundle.main.bundleIdentifier)
    }

    private func toggle(_ app: IDeviceInstalledApp) {
        guard !model.isLoading, !model.isUninstalling, !blacklist.contains(app.id), restriction(app) == nil else { return }
        if selectedIDs.contains(app.id) { selectedIDs.remove(app.id) }
        else { selectedIDs.insert(app.id) }
    }
}

private struct InstalledAppRow: View {
    let app: IDeviceInstalledApp
    let restriction: String?
    let status: String?
    let isEditing: Bool
    let isSelected: Bool
    let onToggle: () -> Void
    let onUninstall: () -> Void
    let onBlacklist: () -> Void

    var body: some View {
        HStack(spacing: 12) {
            if isEditing {
                Image(systemName: isSelected ? "checkmark.circle.fill" : "circle")
                    .font(.title2).nbThemeForeground(restriction == nil ? .accent : .textSecondary)
                    .nbThemeOpacity(restriction == nil ? 1 : 0.3)
            }
            Image(systemName: "app.fill")
                .font(.system(size: 36)).nbThemeForeground(.accent)
            VStack(alignment: .leading, spacing: 4) {
                Text(app.name).nbThemeForeground(.heading)
                Text(app.id).font(.caption).nbThemeForeground(.textSecondary)
                if let version = app.version {
                    Text(version).font(.caption).nbThemeForeground(.textSecondary)
                }
                if let date = app.registrationDate {
                    Text("Installed or updated \(date.formatted(date: .abbreviated, time: .shortened))")
                        .font(.caption).nbThemeForeground(.textSecondary)
                } else {
                    Text("Install date unavailable").font(.caption).nbThemeForeground(.textSecondary)
                }
                if let restriction {
                    Text(restriction).font(.caption).nbThemeForeground(.textSecondary)
                }
                if let status {
                    Text(status).font(.callout).nbThemeForeground(.textSecondary)
                }
            }
            Spacer(minLength: 0)
        }
        .nbThemeTextRow()
        .contentShape(Rectangle())
        .onTapGesture {
            if isEditing { onToggle() }
            else if restriction == nil { onUninstall() }
        }
        .contextMenu {
            Button("Add to Blacklist", systemImage: "plus.shield", action: onBlacklist)
            if !isEditing, restriction == nil {
                Button("Uninstall from Device…", systemImage: "minus.circle", role: .destructive, action: onUninstall)
            }
        }
    }
}
