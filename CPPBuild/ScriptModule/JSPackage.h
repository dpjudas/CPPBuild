R"xxxx(

class PackageRepository
{
	constructor(subdirectory, name, source) {
		this.subdirectory = subdirectory;
		this.name = name;
		this.source = source;
	}

	toRepositoryDefinition() {
		return {
			subdirectory: this.subdirectory,
			name: this.name,
			source: this.source,
		};
	}
}

class Package
{
	constructor(subdirectory, source) {
		this.subdirectory = subdirectory;
		this.source = source;
	}

	toPackageDefinition() {
		return {
			subdirectory: this.subdirectory,
			source: this.source,
		};
	}
}

)xxxx",