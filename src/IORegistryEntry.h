#ifndef IOKIT_IOREGISTRYENTRY_H
#define IOKIT_IOREGISTRYENTRY_H
#include "IOObject.h"
#include <IOKit/IOReturn.h>
#include <unordered_map>
#include <string>
#include <string_view>
#include <optional>
#include <set>
#include <shared_mutex>
#import <Foundation/NSDictionary.h>

class IORegistryEntry : public IOObject
{
public:
	IORegistryEntry();
	~IORegistryEntry();
	virtual NSDictionary* getProperties();

	// IORegistryEntrySetCFProperties(): a service defines what setting properties on it does
	virtual IOReturn setProperties(NSDictionary* properties);

	const char* className() const override;
	bool conformsTo(const char* className) override;

	std::string_view getPathName(const char* plane);
	// Fails if the entry is not attached to the root in this plane
	std::optional<std::string> getPath(const char* plane);
	std::set<IORegistryEntry*> getParents(const char* plane);
	std::set<IORegistryEntry*> getChildren(const char* plane);
	std::string getName(const char* plane = nullptr);
	uint64_t id() const { return m_id; }

	// Gives the entry another registry ID. No entry may have 'newID' already.
	void changeID(uint64_t newID);

	static IORegistryEntry* root();

	// This call adds a reference!
	static IORegistryEntry* findById(uint64_t id);
	
	// Fails if the entry would become its own ancestor
	bool registerInPlane(const char* plane, const char* pathName, IORegistryEntry* parent);

	// Removes the entry from the plane, from its parents; its own children
	// stay attached to it.
	void detachFromPlane(const char* plane);
protected:
	// The key is the plane name, e.g. kIOServicePlane (as declared in IOKit/IOKitKeys.h)
	std::unordered_map<std::string, std::string> m_name;
	std::unordered_map<std::string, std::set<IORegistryEntry*>> m_parents, m_children;
	uint64_t m_id;

	static std::unordered_map<uint64_t, IORegistryEntry*> m_entriesById;
	static uint64_t m_nextId;
	static std::shared_mutex m_entriesByIdMutex;
};

#endif
