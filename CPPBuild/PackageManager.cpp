
#include "Precomp.h"
#include "PackageManager.h"
#include "Package.h"
#include "HttpClient/HttpClient.h"
#include "IOData/File.h"
#include "IOData/FilePath.h"
#include "IOData/Directory.h"
#include "IOData/MemoryDevice.h"
#include "Zip/ZipReader.h"
#include "Zip/ZipWriter.h"
#include "BuildSetup.h"
#include "CPPBuild.h"
#include <unordered_set>
#include <iostream>
#include <format>

PackageManager::PackageManager(const std::string& workDir) : workDir(workDir)
{
	std::string buildDir = FilePath::combine(workDir, "Build");
	packagesDir = FilePath::combine(buildDir, "Packages");
	reposDir = FilePath::combine(buildDir, "Repos");
}

std::string PackageManager::getPackagePath(const std::string& name)
{
	return FilePath::combine(packagesDir, name);
}

std::string PackageManager::getRepositoryPath(const std::string& name)
{
	return FilePath::combine(reposDir, name);
}

const Package& PackageManager::getPackage(const std::string& name)
{
	auto it = packages.find(name);
	if (it != packages.end())
		return it->second;

	std::string packageDir = FilePath::combine(packagesDir, name);
	try
	{
		Package pkg = Package::fromJson(JsonValue::parse(File::readAllText(FilePath::combine(packageDir, "package.json"))));
		Package& result = packages[name];
		result = pkg;
		return result;
	}
	catch (...)
	{
		throw std::runtime_error("Package '" + name + "' not found");
	}
}

std::string PackageManager::getPackageCacheFilename()
{
	return FilePath::combine(packagesDir, "PackageCache.json");
}

std::string PackageManager::getRepositoryCacheFilename()
{
	return FilePath::combine(reposDir, "RepositoryCache.json");
}

std::map<std::string, std::string> PackageManager::loadCache(const std::string& filename)
{
	try
	{
		JsonValue cache = JsonValue::parse(File::readAllText(filename));
		std::map<std::string, std::string> etags;
		for (const JsonValue& item : cache["etags"].items())
		{
			std::string src = item["source"].to_string();
			std::string etag = item["etag"].to_string();
			if (!src.empty() && !etag.empty())
				etags[src] = etag;
		}
		return etags;
	}
	catch (...)
	{
		return {};
	}
}

void PackageManager::saveCache(const std::string& filename, const std::map<std::string, std::string>& cache)
{
	JsonValue items = JsonValue::array();
	for (auto& it : cache)
	{
		JsonValue item = JsonValue::object();
		item["source"] = JsonValue::string(it.first);
		item["etag"] = JsonValue::string(it.second);
		items.items().push_back(std::move(item));
	}
	JsonValue cacheJson = JsonValue::object();
	cacheJson["etags"] = std::move(items);
	File::writeAllText(filename, cacheJson.to_json());
}

void PackageManager::update(const BuildSetup& setup)
{
	updateRepositories(setup);
	updatePackages(setup);
}

void PackageManager::updateRepositories(const BuildSetup& setup)
{
	Directory::create(reposDir);
	std::map<std::string, std::string> etags = loadCache(getRepositoryCacheFilename());
	for (const BuildPackageRepository& repodesc : setup.project.repositories)
	{
		updateRepository(setup, repodesc, etags);
	}
	saveCache(getRepositoryCacheFilename(), etags);
}

void PackageManager::updatePackages(const BuildSetup& setup)
{
	Directory::create(packagesDir);
	std::map<std::string, std::string> etags = loadCache(getPackageCacheFilename());
	for (const BuildPackage& pkgdesc : setup.project.packages)
	{
		updatePackage(setup, pkgdesc, etags);
	}
	saveCache(getPackageCacheFilename(), etags);
}

void PackageManager::updateRepository(const BuildSetup& setup, const BuildPackageRepository& repodesc, std::map<std::string, std::string>& etags)
{
	bool deleteZip = false;
	std::string zipFilename;

	if ((repodesc.source.size() >= 5 && repodesc.source.substr(0, 5) == "http:") ||
		(repodesc.source.size() >= 6 && repodesc.source.substr(0, 6) == "https:"))
	{
		HttpUri source = repodesc.source;
		zipFilename = FilePath::combine(reposDir, "repo.zip");
		if (download(source, zipFilename, etags[repodesc.source]))
		{
			std::cout << "Downloaded " << repodesc.source << std::endl;
		}
		else
		{
			return;
		}
		deleteZip = true;
	}
	else if (!repodesc.source.empty())
	{
		zipFilename = FilePath::combine(setup.sourcePath, { repodesc.subdirectory, repodesc.source });
	}
	else
	{
		throw std::runtime_error("Empty repository url");
	}

	// unzip repository
	std::unique_ptr<ZipReader> zip = ZipReader::open(File::openExisting(zipFilename));

	std::string repositoryDir = FilePath::combine(reposDir, repodesc.name);
	Directory::create(repositoryDir);
	std::unordered_set<std::string> createdDirs;

	// If the zip file was produced with only one top level folder then remove it
	std::string firstFolder;
	bool removeFirstFolder = true;
	for (const ZipFileEntry& entry : zip->getFiles())
	{
		auto pos = entry.filename.find_first_of("/\\");
		if (pos != std::string::npos && firstFolder.empty())
		{
			firstFolder = entry.filename.substr(0, pos);
		}
		else if (pos == std::string::npos || firstFolder != entry.filename.substr(0, pos))
		{
			removeFirstFolder = false;
			break;
		}
	}

	for (const ZipFileEntry& entry : zip->getFiles())
	{
		if (!entry.filename.empty() && entry.filename.back() != '/' && entry.filename.back() != '\\')
		{
			std::string filename = FilePath::lastComponent(entry.filename);
			std::string path = FilePath::removeLastComponent(entry.filename);
			if (removeFirstFolder)
				path = FilePath::removeFirstComponent(path);
			std::string diskPath = FilePath::combine(repositoryDir, path);
			if (createdDirs.insert(path).second)
				Directory::create(diskPath);
			File::writeAllBytes(FilePath::combine(diskPath, filename), zip->readAllBytes(entry.filename));
		}
	}
	zip.reset();

	// delete temp package
	if (deleteZip)
		File::tryDelete(zipFilename);

	// Configure the repository:
	std::cout << "Configuring repository '" << repodesc.name.c_str() << "'" << std::endl;
	CPPBuild app(repositoryDir);
	app.configure(repositoryDir);

	// Build the repository:
	std::cout << "Building repository '" << repodesc.name.c_str() << "'" << std::endl;
	BuildSetup repositorySetup = app.loadBuildSetup();
	for (const BuildConfiguration& config : repositorySetup.project.configurations)
	{
		app.build("all", config.name);
	}

	// Create the packages:
	std::cout << "Creating packages for repository '" << repodesc.name.c_str() << "'" << std::endl;
	app.createPackage();

	// Import the packages:
	std::string reposPkgDir = FilePath::combine(repositoryDir, "Build/Packages");
	for (const BuildPackageInstaller& repoPkg : repositorySetup.project.packageInstallers)
	{
		std::string packageZip = FilePath::combine(reposPkgDir, repoPkg.name) + ".zip";

		std::unique_ptr<ZipReader> zip = ZipReader::open(File::openExisting(packageZip));
		Package pkg = Package::fromJson(JsonValue::parse(zip->readAllText("package.json")));

		std::string packageDir = FilePath::combine(packagesDir, pkg.name);
		Directory::create(packageDir);
		std::unordered_set<std::string> createdDirs;

		for (const ZipFileEntry& entry : zip->getFiles())
		{
			if (!entry.filename.empty() && entry.filename.back() != '/' && entry.filename.back() != '\\')
			{
				std::string path = FilePath::removeLastComponent(entry.filename);
				if (createdDirs.insert(path).second)
					Directory::create(FilePath::combine(packageDir, path));
				File::writeAllBytes(FilePath::combine(packageDir, entry.filename), zip->readAllBytes(entry.filename));
			}
		}
	}
}

void PackageManager::updatePackage(const BuildSetup& setup, const BuildPackage& pkgdesc, std::map<std::string, std::string>& etags)
{
	bool deletePackageZip = false;
	std::string packageZip;

	if ((pkgdesc.source.size() >= 5 && pkgdesc.source.substr(0, 5) == "http:") ||
		(pkgdesc.source.size() >= 6 && pkgdesc.source.substr(0, 6) == "https:"))
	{
		HttpUri source = pkgdesc.source;
		packageZip = FilePath::combine(packagesDir, "package.zip");
		if (download(source, packageZip, etags[pkgdesc.source]))
		{
			std::cout << "Downloaded " << pkgdesc.source << std::endl;
		}
		else
		{
			return;
		}
		deletePackageZip = true;
	}
	else if (!pkgdesc.source.empty())
	{
		packageZip = FilePath::combine(setup.sourcePath, { pkgdesc.subdirectory, pkgdesc.source });
	}
	else
	{
		throw std::runtime_error("Empty package url");
	}

	// unzip package
	{
		std::unique_ptr<ZipReader> zip = ZipReader::open(File::openExisting(packageZip));

		Package pkg = Package::fromJson(JsonValue::parse(zip->readAllText("package.json")));

		std::string packageDir = FilePath::combine(packagesDir, pkg.name);
		Directory::create(packageDir);
		std::unordered_set<std::string> createdDirs;

		for (const ZipFileEntry& entry : zip->getFiles())
		{
			if (!entry.filename.empty() && entry.filename.back() != '/' && entry.filename.back() != '\\')
			{
				std::string path = FilePath::removeLastComponent(entry.filename);
				if (createdDirs.insert(path).second)
					Directory::create(FilePath::combine(packageDir, path));
				File::writeAllBytes(FilePath::combine(packageDir, entry.filename), zip->readAllBytes(entry.filename));
			}
		}
	}

	// delete temp package
	if (deletePackageZip)
		File::tryDelete(packageZip);
}

bool PackageManager::download(const HttpUri& url, const std::string& filename, std::string& etag)
{
	HttpUri curUrl = url;
	int maxRedirects = 3;
	for (int redirectCount = 0; redirectCount < maxRedirects + 1; redirectCount++)
	{
		HttpRequest request("GET", curUrl);
		if (!etag.empty())
			request.headers["If-None-Match"] = etag;
		HttpResponse response = HttpClient::send(request);
		if (response.statusCode == 200)
		{
			etag = response.getHeader("ETag");
			File::writeAllBytes(filename, response.data.data(), response.data.size());
			return true;
		}
		else if (response.statusCode == 301 || response.statusCode == 302 || response.statusCode == 303 || response.statusCode == 307 || response.statusCode == 308)
		{
			curUrl = response.getHeader("Location");
		}
		else if (response.statusCode == 304)
		{
			return false;
		}
		else
		{
			throw std::runtime_error(std::format("Could not download {}: {} ({})", url.toString(), response.statusText, response.statusCode));
		}
	}
	throw std::runtime_error(std::format("Could not download {}: Too many redirects!", url.toString()));
}

void PackageManager::createPackage(const BuildSetup& setup)
{
	Directory::create(packagesDir);

	for (const BuildPackageInstaller& def : setup.project.packageInstallers)
	{
		std::string sourcePath = FilePath::combine(setup.sourcePath, def.subdirectory);
		std::string packageFilename = FilePath::combine(packagesDir, def.name) + ".zip";

		auto memdevice = MemoryDevice::create();
		auto zip = ZipWriter::create(memdevice);

		Package package;
		package.name = def.name;
		package.defines = def.defines;
		for (const auto& src : def.copyFiles)
			package.copyFiles.push_back(PackageCopyFile{ src.src, src.dest });
		package.cCompileOptions = def.cCompileOptions;
		package.cxxCompileOptions = def.cxxCompileOptions;
		package.linkOptions = def.linkOptions;
		package.includePaths = def.includePaths;
		package.linkLibraries = def.linkLibraries;
		package.libraryPaths = def.libraryPaths;
		for (const auto& configdef : def.configurations)
		{
			PackageConfiguration config;
			config.defines = configdef.second.defines;
			config.cCompileOptions = configdef.second.cCompileOptions;
			config.cxxCompileOptions = configdef.second.cxxCompileOptions;
			config.linkOptions = configdef.second.linkOptions;
			config.includePaths = configdef.second.includePaths;
			config.linkLibraries = configdef.second.linkLibraries;
			config.libraryPaths = configdef.second.libraryPaths;
			for (const auto& src : configdef.second.copyFiles)
				config.copyFiles.push_back(PackageCopyFile{ src.src, src.dest });
			package.configurations[configdef.first] = std::move(config);
		}

		std::string packageJson = package.toJson().to_json();
		zip->addFile("package.json", true, packageJson.data(), packageJson.size());

		for (const auto& file : def.files)
		{
			std::shared_ptr<DataBuffer> data = File::readAllBytes(FilePath::combine(sourcePath, file.src));
			zip->addFile(file.dest, true, data->data(), data->size());
		}

		zip->writeToc();
		zip.reset();
		File::writeAllBytes(FilePath::combine(packagesDir, packageFilename), memdevice->buffer());
	}
}
