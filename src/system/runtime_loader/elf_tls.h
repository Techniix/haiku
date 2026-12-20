/*
 * Copyright 2014, Paweł Dziepak, pdziepak@quarnos.org.
 * Distributed under the terms of the MIT License.
 */
#ifndef ELF_TLS_H
#define ELF_TLS_H


#include "runtime_loader_private.h"
#include "utility.h"


class TLSBlock;

class TLSBlockTemplate {
public:
						TLSBlockTemplate() {}
	inline				TLSBlockTemplate(void* address, size_t fileSize,
							size_t memorySize, size_t memoryAlignment);

			void		SetGeneration(unsigned generation)
							{ fGeneration = generation; }
			unsigned	Generation() const	{ return fGeneration; }

			void		SetBaseAddress(addr_t baseAddress);

			TLSBlock	CreateBlock();

private:
			unsigned	fGeneration;

			void*		fAddress;
			size_t		fFileSize;
			size_t		fMemorySize;
			size_t		fMemoryAlignment;
};

class TLSBlockTemplates {
public:
	static	TLSBlockTemplates&	Get();

			unsigned	Register(const TLSBlockTemplate& block);
			void		Unregister(unsigned dso);

			void		SetBaseAddress(unsigned dso, addr_t baseAddress);

			unsigned	GetGeneration(unsigned dso) const;
			unsigned	CurrentGeneration() const;
			unsigned	Count() const	{ return fTemplates.size(); }

			TLSBlock	CreateBlock(unsigned dso);

private:
	inline				TLSBlockTemplates();

	static	TLSBlockTemplates*	fInstance;

			unsigned	fGeneration;
				// read without the lock by get_tls_address()'s fast path

			utility::vector<TLSBlockTemplate>	fTemplates;
			utility::vector<unsigned>	fFreeDSOs;
};


TLSBlockTemplate::TLSBlockTemplate(void* address, size_t fileSize,
	size_t memorySize, size_t memoryAlignment)
	:
	fAddress(address),
	fFileSize(fileSize),
	fMemorySize(memorySize),
	fMemoryAlignment(memoryAlignment)
{
}


void*		get_tls_address(unsigned dso, addr_t offset);
void		destroy_thread_tls();
status_t	tls_reinit_after_fork();


#endif	// ELF_TLS_H
