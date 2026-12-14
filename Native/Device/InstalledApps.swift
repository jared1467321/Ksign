import Foundation

/// A device-reported snapshot, independent of Asign's library and IPA files.
public struct IDeviceInstalledApp: Decodable, Identifiable, Sendable {
    public let bundleIdentifier: String
    public let name: String
    public let version: String?
    public let applicationIdentifier: String?
    public let installationPath: String?
    public let applicationType: String?
    public let isRemovable: Bool?
    public var registrationDate: Date?
    public internal(set) var trackingRestriction: String? = nil
    public var id: String { bundleIdentifier }
    public var hasCopyIdentifier: Bool { canonicalPath != nil || registrationDate != nil }

    private enum CodingKeys: String, CodingKey {
        case bundleIdentifier, name, version, applicationIdentifier, installationPath, applicationType, isRemovable, registrationDate
    }

    /// Newest device registration first, unknown dates last. Stable ties keep
    /// the list from jumping when dates are unavailable or shared by a batch.
    public static func newestFirst(_ lhs: Self, _ rhs: Self) -> Bool {
        switch (lhs.registrationDate, rhs.registrationDate) {
        case let (left?, right?) where left != right: return left > right
        case (.some, .none): return true
        case (.none, .some): return false
        default:
            let order = lhs.name.localizedStandardCompare(rhs.name)
            return order == .orderedSame ? lhs.id < rhs.id : order == .orderedAscending
        }
    }

    public func removalRestriction(hostBundleIdentifier: String?) -> String? {
        if bundleIdentifier == hostBundleIdentifier {
            return "Asign cannot uninstall itself. Remove it from the Home Screen if needed."
        }
        if applicationType != "User" || isRemovable == false {
            return "iOS does not allow Asign to remove this app."
        }
        if bundleIdentifier.isEmpty || bundleIdentifier.contains("\0") ||
            bundleIdentifier.rangeOfCharacter(from: .whitespacesAndNewlines) != nil {
            return "The installed app's bundle identifier is invalid. Refresh the installed-app list."
        }
        return trackingRestriction
    }

    func matchesReviewedCopy(_ app: Self) -> Bool {
        guard hasCopyIdentifier, id == app.id, applicationIdentifier == app.applicationIdentifier,
              version == app.version else { return false }
        return (canonicalPath == nil || canonicalPath == app.canonicalPath) &&
            (registrationDate == nil || registrationDate == app.registrationDate)
    }

    private var canonicalPath: String? {
        installationPath.flatMap { $0.isEmpty ? nil : Self.canonical($0) }
    }

    static func canonical(_ path: String) -> String {
        path.hasPrefix("/private/var/") ? String(path.dropFirst("/private".count)) : path
    }
}
