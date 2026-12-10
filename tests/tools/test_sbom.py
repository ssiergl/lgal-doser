# SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
# SPDX-License-Identifier: GPL-3.0-or-later

# The SBOM gives the firmware version to the own packages of this repository; the shared core, a
# component from its own repository, keeps its own version. Packages as esp-idf-sbom writes them.
import sbom

OWN = "Organization: LG Aquatic Life"


def pkg(name, version, supplier=OWN, repo="", purl=""):
    refs = [{"referenceCategory": "OTHER", "referenceType": "repository", "referenceLocator": repo}] if repo else []
    if purl:
        refs.append({"referenceCategory": "PACKAGE-MANAGER", "referenceType": "purl", "referenceLocator": purl})
    return {"name": name, "supplier": supplier, "versionInfo": version, **({"externalRefs": refs} if refs else {})}


def build_sbom(version):
    doc = {"packages": [
        pkg("project-lgal_doser", version, repo="https://github.com/ssiergl/lgal-doser",
            purl="pkg:github/ssiergl/lgal-doser@" + version),
        pkg("component-main", "v0.1.2-5-g1234567"),
        pkg("component-webui", ""),
        pkg("component-lgal_core", "1.1.0", repo="https://github.com/ssiergl/lgal-core.git@aeeef7e",
            purl="pkg:github/ssiergl/lgal-core@aeeef7e"),
        pkg("component-mdns", "1.15.1", supplier="Organization: Espressif Systems (Shanghai) CO LTD"),
    ]}
    sbom.set_versions(doc, version)
    return doc


def versions(doc):
    return {p["name"]: p["versionInfo"] for p in doc["packages"]}


def purls(doc):
    return {p["name"]: r["referenceLocator"] for p in doc["packages"] for r in p.get("externalRefs", [])
            if r["referenceType"] == "purl"}


def test_own_packages_get_the_firmware_version():
    v = versions(build_sbom("0.1.3"))
    assert v["project-lgal_doser"] == v["component-main"] == v["component-webui"] == "0.1.3"


def test_core_from_its_own_repository_keeps_its_version():
    assert versions(build_sbom("0.1.3"))["component-lgal_core"] == "1.1.0"


def test_packages_of_other_suppliers_keep_their_version():
    assert versions(build_sbom("0.1.3"))["component-mdns"] == "1.15.1"


def test_firmware_purl_names_the_release_tag_and_the_core_its_commit():
    p = purls(build_sbom("0.1.3-rc.2"))
    assert p["project-lgal_doser"] == "pkg:github/ssiergl/lgal-doser@v0.1.3-rc.2"
    assert p["component-lgal_core"] == "pkg:github/ssiergl/lgal-core@aeeef7e"
