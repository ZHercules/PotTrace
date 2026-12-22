# Privacy playback implementation plan

> **For agentic workers:** Use superpowers:executing-plans for the integration sequence. Steps use checkbox syntax for tracking.

**Goal**  Protect saved playback while recording unattended and showing an ordinary visitor list.
**Architecture**  The Windows host owns the installation directory. Both players consult a local, protected capture policy. A single serialized writer seals authorized observations before publishing summaries. Owner access expires with its window.
**Tech Stack**  .NET 10, WPF, SQLite, SQLCipher, libsodium, Windows DPAPI, native C++.
**Spec**  [Scope](../specs/2026-12-19-stability-privacy-design.md), [storage](../specs/2026-12-19-encrypted-history-design.md), [last UI decisions](../specs/2026-12-19-privacy-interface-design.md).

## Global constraints

Windows x64, PotPlayer and mpv. Password or offline recovery only. Default hidden and no recording in manual privacy. Never open legacy history on a protected startup. Use disposable data for tests.

## Review focus

- A missing policy must stop capture without creating a replacement history.
- A second viewing with the same title must have an independent grant.
- An old capture revision must never bridge a pause.
- A release at 2,999 ms must not open a prompt. A five-second release must work.
- A canceled authentication must never restore an owner window.

## A. Storage

- [x] Write Vault tests in tests/PotTrace.Storage.Tests for wrong password, recovery, missing binding, sealed append and replay. Run dotnet test tests/PotTrace.Storage.Tests --filter Vault.
- [x] In src/PotTrace.Storage/Database.cs and Vault*.cs provide PrivacyVault.Create, Open, Append, Drain, Unlock, Reset and SetPolicy. Return a disposable VaultOwner for private reads.
- [x] Re-run the tests and inspect for plaintext before committing.

## B. WPF

- [x] Write PrivacyUi tests in tests/PotTrace.App.Tests covering release timing and cancellation. Run dotnet test tests/PotTrace.App.Tests --filter Privacy.
- [x] In src/PotTrace.App/Views/Privacy*.cs implement PrivacyWindow, AttachEntry and Setup. Use PrivacyAccess only after explicit verification. Drop late results on lock.
- [x] Re-run tests, check visitor record management without identity hints, and review the window lifetime before committing.

## C. Players

- [x] Add native test vectors covering folder components, policy failure and stale revisions in tests/native.
- [x] Update native/ readers for protected capture and original video. Add CaptureRevision and PrivacyLock to src/PotTrace.Contracts/PlaybackEvent.cs.
- [x] Run native checks for both players and verify old clients cannot write private data through the host.

## D. Integration

- [x] In tests/PotTrace.Storage.Tests/PrivacyServiceTests.cs exercise two plays of one source, strict thresholds, scope changes and automatic publication without owner access.
- [x] Implement PrivacyService, PrivacyAccess, PrivacyPolicy and public projection in src/PotTrace.Storage. Save grants for each completed session. Build the preview and public list using the same reducer.
- [x] In src/PotTrace.App/AppHost.cs and Views/MainWindow.xaml.cs choose the protected route before opening the legacy database. Publish policy revisions atomically and reject stale frames.
- [x] Run dotnet test PotTrace.sln and build both products. Document uncovered real-player, stress and recovery cases before committing.

See [development notes and remaining validation](../../privacy-playback-development.md).
