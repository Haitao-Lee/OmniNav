//----------------------------------------------------------------------------
//
//  Copyright (C) 2017, Northern Digital Inc. All rights reserved.
//
//  All Northern Digital Inc. ("NDI") Media and/or Sample Code and/or Sample Code
//  Documentation (collectively referred to as "Sample Code") is licensed and provided "as
//  is" without warranty of any kind. The licensee, by use of the Sample Code, warrants to
//  NDI that the Sample Code is fit for the use and purpose for which the licensee intends to
//  use the Sample Code. NDI makes no warranties, express or implied, that the functions
//  contained in the Sample Code will meet the licensee's requirements or that the operation
//  of the programs contained therein will be error free. This warranty as expressed herein is
//  exclusive and NDI expressly disclaims any and all express and/or implied, in fact or in
//  law, warranties, representations, and conditions of every kind pertaining in any way to
//  the Sample Code licensed and provided by NDI hereunder, including without limitation,
//  each warranty and/or condition of quality, merchantability, description, operation,
//  adequacy, suitability, fitness for particular purpose, title, interference with use or
//  enjoyment, and/or non infringement, whether express or implied by statute, common law,
//  usage of trade, course of dealing, custom, or otherwise. No NDI dealer, distributor, agent
//  or employee is authorized to make any modification or addition to this warranty.
//  In no event shall NDI nor any of its employees be liable for any direct, indirect,
//  incidental, special, exemplary, or consequential damages, sundry damages or any
//  damages whatsoever, including, but not limited to, procurement of substitute goods or
//  services, loss of use, data or profits, or business interruption, however caused. In no
//  event shall NDI's liability to the licensee exceed the amount paid by the licensee for the
//  Sample Code or any NDI products that accompany the Sample Code. The said limitations
//  and exclusions of liability shall apply whether or not any such damages are construed as
//  arising from a breach of a representation, warranty, guarantee, covenant, obligation,
//  condition or fundamental term or on any theory of liability, whether in contract, strict
//  liability, or tort (including negligence or otherwise) arising in any way out of the use of
//  the Sample Code even if advised of the possibility of such damage. In no event shall
//  NDI be liable for any claims, losses, damages, judgments, costs, awards, expenses or
//  liabilities of any kind whatsoever arising directly or indirectly from any injury to person
//  or property, arising from the Sample Code or any use thereof
//
//----------------------------------------------------------------------------
#include <iomanip>
#include <algorithm>
#include <chrono>
#include <sstream>
#include <stdexcept>

#include "BufferedReader.h"
#include "SystemCRC.h"

BufferedReader::BufferedReader(Connection* connection)
{
	connection_ = connection;
	currentIndex_ = 0;
}

std::string BufferedReader::toString() const
{
	std::stringstream stream;
	stream << std::hex << std::setfill('0');

	for ( int i = 0; i < buffer_.size(); i++)
	{
		stream << std::setw(2) << static_cast<unsigned>(buffer_[i]) << " ";
	}

	return stream.str();
}

std::string BufferedReader::getData(size_t start, size_t length) const
{
	if (start > buffer_.size() || length > buffer_.size() - start || length == 0)
		return {};
	return std::string(reinterpret_cast<const char*>(buffer_.data() + start), length);
}

bool BufferedReader::matchesCRC16(const SystemCRC& crc, size_t start, uint16_t length,
                                 uint16_t expected) const
{
	if (start > buffer_.size() || length > buffer_.size() - start) return false;
	const char* data = length ? reinterpret_cast<const char*>(buffer_.data() + start) : "";
	return crc.calculateCRC16(data, length) == expected;
}

bool BufferedReader::readBytes(int numBytes)
{
	if (!connection_ || numBytes < 0) return false;
	const size_t originalSize = buffer_.size();
	buffer_.resize(originalSize + numBytes);
	int received = 0;
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
	while (received < numBytes)
	{
		if (std::chrono::steady_clock::now() >= deadline) {
			buffer_.resize(originalSize);
			return false;
		}
		const int count = connection_->read(buffer_.data() + originalSize + received,
		                                    numBytes - received);
		if (count <= 0 || count > numBytes - received)
		{
			buffer_.resize(originalSize);
			return false;
		}
		received += count;
	}
	return true;
}

void BufferedReader::discardTrailer(size_t length)
{
	if (length > buffer_.size() || static_cast<size_t>(currentIndex_) > buffer_.size() - length)
		throw std::out_of_range("Invalid NDI trailer");
	buffer_.resize(buffer_.size() - length);
}

void BufferedReader::skipBytes(int numBytes)
{
	const auto next = static_cast<int64_t>(currentIndex_) + numBytes;
	if (next < 0 || static_cast<size_t>(next) > std::min(limit_, buffer_.size()))
		throw std::out_of_range("Invalid NDI packet position");
	currentIndex_ = static_cast<int>(next);
}

byte_t BufferedReader::get_byte()
{
	if (remaining() == 0) throw std::out_of_range("Incomplete NDI packet");
	const auto value = buffer_.at(currentIndex_);
	++currentIndex_;
	return value;
}

size_t BufferedReader::remaining() const
{
	return std::min(limit_, buffer_.size()) - static_cast<size_t>(currentIndex_);
}

BufferedReader::ScopedReadLimit::ScopedReadLimit(BufferedReader& reader, size_t length)
	: reader_(reader), previous_(reader.limit_)
{
	if (length > reader.remaining()) throw std::out_of_range("NDI component exceeds packet");
	reader_.limit_ = static_cast<size_t>(reader.currentIndex_) + length;
}

BufferedReader::ScopedReadLimit::~ScopedReadLimit()
{
	reader_.limit_ = previous_;
}

uint16_t BufferedReader::get_uint16()
{
	// The data is little-endian = least significant byte (LSB) in lowest memory address
	// Therefore, we need to construct the 16 bit integer by shifting and adding the two 8 bit bytes
	uint16_t retVal = get_byte();
	retVal += get_byte() << 8;
	return retVal;
}

uint32_t BufferedReader::get_uint32()
{
	// The data is little-endian = least significant byte (LSB) in lowest memory address
	// Therefore, we need to construct the 32 bit integer by shifting and adding the four 8 bit bytes
	uint32_t retVal = get_byte();
	retVal |= static_cast<uint32_t>(get_byte()) << 8;
	retVal |= static_cast<uint32_t>(get_byte()) << 16;
	retVal |= static_cast<uint32_t>(get_byte()) << 24;
	return retVal;
}

double BufferedReader::get_double()
{
	// Read the little endian float and convert it to a double
	float retVal = 0.0f;
	char* ptr = (char*)&retVal;
	ptr[0] = get_byte();
	ptr[1] = get_byte();
	ptr[2] = get_byte();
	ptr[3] = get_byte();
	return (double)retVal;
}
