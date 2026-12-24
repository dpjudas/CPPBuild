#pragma once

#include "Package.h"

class HttpUri;
class BuildSetup;
class BuildPackage;
class BuildPackageRepository;

class PackageManager
{
public:
	PackageManager(const std::string& workDir);

	void createPackage(const BuildSetup& setup);

	void update(const BuildSetup& setup);

	const Package& getPackage(const std::string& name);
	std::string getPackagePath(const std::string& name);

	std::string getRepositoryPath(const std::string& name);

private:
	void updateRepositories(const BuildSetup& setup);
	void updatePackages(const BuildSetup& setup);

	void updateRepository(const BuildSetup& setup, const BuildPackageRepository& repodesc, std::map<std::string, std::string>& etags);
	void updatePackage(const BuildSetup& setup, const BuildPackage& pkgdesc, std::map<std::string, std::string>& etags);

	bool download(const HttpUri& url, const std::string& filename, std::string& etag);

	std::string getPackageCacheFilename();
	std::string getRepositoryCacheFilename();

	std::map<std::string, std::string> loadCache(const std::string& filename);
	void saveCache(const std::string& filename, const std::map<std::string, std::string>& cache);

	std::string workDir;
	std::string packagesDir;
	std::string reposDir;
	std::map<std::string, Package> packages;
};
