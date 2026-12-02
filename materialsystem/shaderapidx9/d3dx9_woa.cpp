// The WoA renderer uses the bundled D3DX types, with DirectXMath providing
// the operations used by the D3D9 shader API.
#include "togl/rendermechanism.h"

#include <DirectXMath.h>
#include <new>
#include <vector>

using namespace DirectX;

static XMMATRIX LoadMatrix( const D3DXMATRIX *matrix )
{
	const XMFLOAT4X4 values( &matrix->m[0][0] );
	return XMLoadFloat4x4( &values );
}

static D3DXMATRIX *StoreMatrix( D3DXMATRIX *out, FXMMATRIX matrix )
{
	XMFLOAT4X4 values;
	XMStoreFloat4x4( &values, matrix );
	memcpy( out->m, values.m, sizeof( values.m ) );
	return out;
}

D3DXMATRIX *WINAPI D3DXMatrixMultiply( D3DXMATRIX *out, const D3DXMATRIX *first, const D3DXMATRIX *second )
{
	return StoreMatrix( out, XMMatrixMultiply( LoadMatrix( first ), LoadMatrix( second ) ) );
}

D3DXMATRIX *WINAPI D3DXMatrixInverse( D3DXMATRIX *out, FLOAT *determinant, const D3DXMATRIX *matrix )
{
	XMVECTOR det;
	const XMMATRIX inverse = XMMatrixInverse( &det, LoadMatrix( matrix ) );
	const float value = XMVectorGetX( det );
	if ( determinant )
		*determinant = value;
	return value == 0.0f ? nullptr : StoreMatrix( out, inverse );
}

D3DXMATRIX *WINAPI D3DXMatrixTranspose( D3DXMATRIX *out, const D3DXMATRIX *matrix )
{
	return StoreMatrix( out, XMMatrixTranspose( LoadMatrix( matrix ) ) );
}

D3DXMATRIX *WINAPI D3DXMatrixTranslation( D3DXMATRIX *out, FLOAT x, FLOAT y, FLOAT z )
{
	return StoreMatrix( out, XMMatrixTranslation( x, y, z ) );
}

D3DXMATRIX *WINAPI D3DXMatrixOrthoOffCenterRH( D3DXMATRIX *out, FLOAT left, FLOAT right, FLOAT bottom, FLOAT top, FLOAT nearZ, FLOAT farZ )
{
	return StoreMatrix( out, XMMatrixOrthographicOffCenterRH( left, right, bottom, top, nearZ, farZ ) );
}

D3DXMATRIX *WINAPI D3DXMatrixPerspectiveRH( D3DXMATRIX *out, FLOAT width, FLOAT height, FLOAT nearZ, FLOAT farZ )
{
	return StoreMatrix( out, XMMatrixPerspectiveRH( width, height, nearZ, farZ ) );
}

D3DXMATRIX *WINAPI D3DXMatrixPerspectiveOffCenterRH( D3DXMATRIX *out, FLOAT left, FLOAT right, FLOAT bottom, FLOAT top, FLOAT nearZ, FLOAT farZ )
{
	return StoreMatrix( out, XMMatrixPerspectiveOffCenterRH( left, right, bottom, top, nearZ, farZ ) );
}

D3DXVECTOR3 *WINAPI D3DXVec3TransformCoord( D3DXVECTOR3 *out, const D3DXVECTOR3 *vector, const D3DXMATRIX *matrix )
{
	const XMFLOAT3 values( vector->x, vector->y, vector->z );
	XMFLOAT3 result;
	XMStoreFloat3( &result, XMVector3TransformCoord( XMLoadFloat3( &values ), LoadMatrix( matrix ) ) );
	*out = D3DXVECTOR3( result.x, result.y, result.z );
	return out;
}

D3DXVECTOR4 *WINAPI D3DXVec4Transform( D3DXVECTOR4 *out, const D3DXVECTOR4 *vector, const D3DXMATRIX *matrix )
{
	const XMVECTOR value = XMVectorSet( vector->x, vector->y, vector->z, vector->w );
	XMFLOAT4 result;
	XMStoreFloat4( &result, XMVector4Transform( value, LoadMatrix( matrix ) ) );
	*out = D3DXVECTOR4( result.x, result.y, result.z, result.w );
	return out;
}

D3DXVECTOR4 *WINAPI D3DXVec4Normalize( D3DXVECTOR4 *out, const D3DXVECTOR4 *vector )
{
	const XMVECTOR value = XMVectorSet( vector->x, vector->y, vector->z, vector->w );
	XMFLOAT4 result;
	XMStoreFloat4( &result, XMVector4Normalize( value ) );
	*out = D3DXVECTOR4( result.x, result.y, result.z, result.w );
	return out;
}

D3DXPLANE *WINAPI D3DXPlaneNormalize( D3DXPLANE *out, const D3DXPLANE *plane )
{
	const XMVECTOR value = XMVectorSet( plane->a, plane->b, plane->c, plane->d );
	XMFLOAT4 result;
	XMStoreFloat4( &result, XMPlaneNormalize( value ) );
	*out = D3DXPLANE( result.x, result.y, result.z, result.w );
	return out;
}

D3DXPLANE *WINAPI D3DXPlaneTransform( D3DXPLANE *out, const D3DXPLANE *plane, const D3DXMATRIX *matrix )
{
	const XMVECTOR value = XMVectorSet( plane->a, plane->b, plane->c, plane->d );
	XMFLOAT4 result;
	XMStoreFloat4( &result, XMPlaneTransform( value, LoadMatrix( matrix ) ) );
	*out = D3DXPLANE( result.x, result.y, result.z, result.w );
	return out;
}

DWORD WINAPI D3DXGetShaderVersion( const DWORD *shader )
{
	return shader ? shader[0] : 0;
}

const IID IID_ID3DXMatrixStack = { 0xc7885ba7, 0xf990, 0x4fe7, { 0x92, 0x2d, 0x85, 0x15, 0xe4, 0x77, 0xdd, 0x85 } };

class CWoAMatrixStack final : public ID3DXMatrixStack
{
public:
	CWoAMatrixStack() : m_Matrices( 1 )
	{
		LoadIdentity();
	}

	STDMETHODIMP QueryInterface( REFIID iid, void **out ) override
	{
		if ( !out )
			return E_POINTER;
		if ( iid != __uuidof( IUnknown ) && iid != IID_ID3DXMatrixStack )
		{
			*out = nullptr;
			return E_NOINTERFACE;
		}
		*out = static_cast<ID3DXMatrixStack *>( this );
		AddRef();
		return S_OK;
	}

	STDMETHODIMP_( ULONG ) AddRef() override
	{
		return InterlockedIncrement( &m_RefCount );
	}

	STDMETHODIMP_( ULONG ) Release() override
	{
		const ULONG refs = InterlockedDecrement( &m_RefCount );
		if ( refs == 0 )
			delete this;
		return refs;
	}

	STDMETHODIMP Push() override
	{
		try
		{
			m_Matrices.push_back( m_Matrices.back() );
		}
		catch ( const std::bad_alloc & )
		{
			return E_OUTOFMEMORY;
		}
		return S_OK;
	}

	STDMETHODIMP Pop() override
	{
		if ( m_Matrices.size() > 1 )
			m_Matrices.pop_back();
		return S_OK;
	}

	STDMETHODIMP LoadIdentity() override
	{
		D3DXMatrixIdentity( GetTop() );
		return S_OK;
	}

	STDMETHODIMP LoadMatrix( const D3DXMATRIX *matrix ) override
	{
		*GetTop() = *matrix;
		return S_OK;
	}

	STDMETHODIMP MultMatrix( const D3DXMATRIX *matrix ) override
	{
		return Multiply( ::LoadMatrix( matrix ), false );
	}

	STDMETHODIMP MultMatrixLocal( const D3DXMATRIX *matrix ) override
	{
		return Multiply( ::LoadMatrix( matrix ), true );
	}

	STDMETHODIMP RotateAxis( const D3DXVECTOR3 *axis, FLOAT angle ) override
	{
		return Multiply( XMMatrixRotationAxis( XMVectorSet( axis->x, axis->y, axis->z, 0.0f ), angle ), false );
	}

	STDMETHODIMP RotateAxisLocal( const D3DXVECTOR3 *axis, FLOAT angle ) override
	{
		return Multiply( XMMatrixRotationAxis( XMVectorSet( axis->x, axis->y, axis->z, 0.0f ), angle ), true );
	}

	STDMETHODIMP RotateYawPitchRoll( FLOAT yaw, FLOAT pitch, FLOAT roll ) override
	{
		return Multiply( XMMatrixRotationRollPitchYaw( pitch, yaw, roll ), false );
	}

	STDMETHODIMP RotateYawPitchRollLocal( FLOAT yaw, FLOAT pitch, FLOAT roll ) override
	{
		return Multiply( XMMatrixRotationRollPitchYaw( pitch, yaw, roll ), true );
	}

	STDMETHODIMP Scale( FLOAT x, FLOAT y, FLOAT z ) override
	{
		return Multiply( XMMatrixScaling( x, y, z ), false );
	}

	STDMETHODIMP ScaleLocal( FLOAT x, FLOAT y, FLOAT z ) override
	{
		return Multiply( XMMatrixScaling( x, y, z ), true );
	}

	STDMETHODIMP Translate( FLOAT x, FLOAT y, FLOAT z ) override
	{
		return Multiply( XMMatrixTranslation( x, y, z ), false );
	}

	STDMETHODIMP TranslateLocal( FLOAT x, FLOAT y, FLOAT z ) override
	{
		return Multiply( XMMatrixTranslation( x, y, z ), true );
	}

	STDMETHODIMP_( D3DXMATRIX * ) GetTop() override
	{
		return &m_Matrices.back();
	}

private:
	HRESULT Multiply( FXMMATRIX matrix, bool local )
	{
		const XMMATRIX top = ::LoadMatrix( GetTop() );
		StoreMatrix( GetTop(), local ? XMMatrixMultiply( matrix, top ) : XMMatrixMultiply( top, matrix ) );
		return S_OK;
	}

	LONG m_RefCount = 1;
	std::vector<D3DXMATRIX> m_Matrices;
};

HRESULT WINAPI D3DXCreateMatrixStack( DWORD, LPD3DXMATRIXSTACK *out )
{
	if ( !out )
		return D3DERR_INVALIDCALL;
	*out = nullptr;
	try
	{
		*out = new CWoAMatrixStack;
	}
	catch ( const std::bad_alloc & )
	{
		return E_OUTOFMEMORY;
	}
	return S_OK;
}
